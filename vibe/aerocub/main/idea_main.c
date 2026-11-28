// SPDX-License-Identifier: Apache-2.0
#include "esp_iris.h"
#include "board_io.h"
#include "iris_ota_support.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_vfs.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "nvs_flash.h"

#define RELAY_PORT 3333
#define SPEAKER_PORT 3334

static const char *TAG = "relay";
static volatile int relay_client = -1;

void aerocub_app_main(void);

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && (id == WIFI_EVENT_STA_START || id == WIFI_EVENT_STA_DISCONNECTED)) {
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *got = data;
        ESP_LOGW(TAG, "Wi-Fi up: relay at " IPSTR ":%d", IP2STR(&got->ip_info.ip), RELAY_PORT);
    }
}

static void wifi_start(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    esp_err_t err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_ERROR_CHECK(err);
    }
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    // Without build-time credentials, reuse the station config Vibe Mode stored in NVS.
    if (AEROCUB_WIFI_SSID[0]) {
        wifi_config_t config = {0};
        strlcpy((char *)config.sta.ssid, AEROCUB_WIFI_SSID, sizeof(config.sta.ssid));
        strlcpy((char *)config.sta.password, AEROCUB_WIFI_PASS, sizeof(config.sta.password));
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &config));
    } else {
        wifi_config_t stored = {0};
        esp_wifi_get_config(WIFI_IF_STA, &stored);
        ESP_LOGI(TAG, "using stored Wi-Fi \"%s\"", (char *)stored.sta.ssid);
    }
    // Power save adds 100+ ms of latency to every relay packet.
    esp_wifi_set_ps(WIFI_PS_NONE);
    ESP_ERROR_CHECK(esp_wifi_start());
}

static void drop_client(void)
{
    const int fd = relay_client;
    relay_client = -1;
    if (fd >= 0) {
        close(fd);
    }
}

// One relay client at a time; a new connection replaces a stale one.
static void relay_listen(void *arg)
{
    const int server = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    const int on = 1;
    setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(RELAY_PORT)};
    if (server < 0 || bind(server, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(server, 1) != 0) {
        ESP_LOGE(TAG, "relay listener failed: %d", errno);
        vTaskDelete(NULL);
    }
    for (;;) {
        const int client = accept(server, NULL, NULL);
        if (client < 0) {
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        setsockopt(client, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
        drop_client();
        relay_client = client;
        ESP_LOGW(TAG, "relay client connected");
    }
}

// The relay streams the agent's spoken reply here as raw mono 16 kHz PCM, one connection per reply.
static void speaker_listen(void *arg)
{
    const int server = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    const int on = 1;
    setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(SPEAKER_PORT)};
    if (server < 0 || bind(server, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(server, 1) != 0) {
        ESP_LOGE(TAG, "speaker listener failed: %d", errno);
        vTaskDelete(NULL);
    }
    for (;;) {
        const int client = accept(server, NULL, NULL);
        if (client < 0) {
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        // A stalled relay must not hold the speaker forever.
        const struct timeval timeout = {.tv_sec = 2};
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        board_speaker_play(client);
        close(client);
    }
}

static ssize_t relay_read(int fd, void *dst, size_t size)
{
    const int client = relay_client;
    if (client < 0) {
        errno = EAGAIN;
        return -1;
    }
    const ssize_t count = recv(client, dst, size, MSG_DONTWAIT);
    if (count == 0 || (count < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
        drop_client();
        errno = EAGAIN;
        return -1;
    }
    return count;
}

static ssize_t relay_write(int fd, const void *data, size_t size)
{
    const int client = relay_client;
    if (client < 0) {
        return size;  // no relay: drop output like an unread console
    }
    const ssize_t count = send(client, data, size, 0);
    if (count < 0) {
        drop_client();
        return size;
    }
    return count;
}

static int relay_open(const char *path, int flags, int mode)
{
    return 0;
}

static int relay_close(int fd)
{
    return 0;
}

static int relay_fcntl(int fd, int cmd, int arg)
{
    return 0;
}

/* ESP-Iris owns TinyUSB here, so the pet's voice relay runs over Wi-Fi as /dev/relay. */
int pet_usb_console_start(void)
{
    static const esp_vfs_t vfs = {
        .flags = ESP_VFS_FLAG_DEFAULT,
        .write = relay_write,
        .read = relay_read,
        .open = relay_open,
        .close = relay_close,
        .fcntl = relay_fcntl,
    };
    if (esp_vfs_register("/dev/relay", &vfs, NULL) != ESP_OK) {
        ESP_LOGW(TAG, "no Wi-Fi relay");
        return fcntl(STDIN_FILENO, F_SETFL, O_NONBLOCK) == 0 ? STDIN_FILENO : -1;
    }
    wifi_start();
    xTaskCreate(relay_listen, "relay_listen", 3072, NULL, 5, NULL);
    xTaskCreate(speaker_listen, "speaker_listen", 4096, NULL, 4, NULL);
    return open("/dev/relay", O_RDWR);
}

void app_main(void)
{
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_iris_boot_probe());
    ESP_ERROR_CHECK(nvs_flash_init());
    /* Keep the enter-Vibe-Mode RPC alive even if the pet UI fails. */
    iris_ota_support_start();
    aerocub_app_main();
}
