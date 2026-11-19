#include "board_io.h"

#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>

#include "bsp/esp_mosaico.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

enum {
    AUDIO_FRAMES = BSP_AUDIO_DEFAULT_SAMPLE_RATE / 4,
    AUDIO_SAMPLES = AUDIO_FRAMES * BSP_AUDIO_DEFAULT_CHANNELS,
};

static const char *TAG = "aerocub_io";
static atomic_uint presses;
static TaskHandle_t audio_task;

static void check_audio(void *context)
{
    (void)context;
    int16_t *clip = NULL;
    const int bytes = AUDIO_SAMPLES * sizeof(*clip);

    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (!clip) {
            clip = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!clip) {
                ESP_LOGW(TAG, "Audio buffer unavailable");
                continue;
            }
        }
        esp_codec_dev_sample_info_t format = {
            .sample_rate = BSP_AUDIO_DEFAULT_SAMPLE_RATE,
            .bits_per_sample = BSP_AUDIO_DEFAULT_BITS_PER_SAMPLE,
            .channel = BSP_AUDIO_DEFAULT_CHANNELS,
        };
        esp_codec_dev_handle_t mic = bsp_audio_codec_microphone_init();
        esp_codec_dev_handle_t speaker = bsp_audio_codec_speaker_init();
        const bool recording = mic && esp_codec_dev_open(mic, &format) == ESP_CODEC_DEV_OK;
        const bool playback = speaker && esp_codec_dev_open(speaker, &format) == ESP_CODEC_DEV_OK;
        if (playback) {
            esp_codec_dev_set_out_vol(speaker, 30);
        }

        int peak = 0;
        if (recording && esp_codec_dev_read(mic, clip, bytes) == ESP_CODEC_DEV_OK) {
            for (int i = 0; i < AUDIO_SAMPLES; ++i) {
                const int level = abs(clip[i]);
                peak = level > peak ? level : peak;
            }
            ESP_LOGI(TAG, "audio: microphone peak %d", peak);
        } else {
            ESP_LOGW(TAG, "Microphone check failed");
        }

        if (peak < 128) {
            const float radians = 6.2831853f * 660.0f / BSP_AUDIO_DEFAULT_SAMPLE_RATE;
            for (int i = 0; i < AUDIO_FRAMES; ++i) {
                const int16_t sample = 4000.0f * sinf(radians * i) * (AUDIO_FRAMES - i) / AUDIO_FRAMES;
                for (int ch = 0; ch < BSP_AUDIO_DEFAULT_CHANNELS; ++ch) {
                    clip[i * BSP_AUDIO_DEFAULT_CHANNELS + ch] = sample;
                }
            }
        }
        if (playback && esp_codec_dev_write(speaker, clip, bytes) == ESP_CODEC_DEV_OK) {
            ESP_LOGI(TAG, "audio: speaker playback");
        } else {
            ESP_LOGW(TAG, "Speaker check failed");
        }
        const bool vibrating = bsp_motor_set(true) == ESP_OK;
        // Allow the queued tail to leave the I2S DMA buffer before closing the codec.
        vTaskDelay(pdMS_TO_TICKS(60));
        if (vibrating) {
            bsp_motor_set(false);
        }
        if (recording) {
            esp_codec_dev_close(mic);
        }
        if (playback) {
            esp_codec_dev_close(speaker);
        }
#if CONFIG_AEROCUB_SIMULATOR
        ESP_LOGI(TAG, "budget: audio_stack=%u", (unsigned)uxTaskGetStackHighWaterMark(NULL));
#endif
    }
}

static void button_pressed(void *button, void *context)
{
    (void)button;
    const unsigned key = (uintptr_t)context;
    atomic_fetch_or(&presses, key);
    if (key == BOARD_AI_PRESSED && audio_task) {
        xTaskNotifyGive(audio_task);
    }
}

void board_io_start(void)
{
    if (xTaskCreate(check_audio, "audio_check", 4096, NULL, 4, &audio_task) != pdPASS) {
        ESP_LOGW(TAG, "Audio check task unavailable");
    }

    button_handle_t ai[BSP_BUTTON_NUM];
    if (bsp_iot_button_create(ai, NULL, BSP_BUTTON_NUM) != ESP_OK ||
        iot_button_register_cb(ai[BSP_BUTTON_AI], BUTTON_PRESS_DOWN, NULL,
                               button_pressed, (void *)BOARD_AI_PRESSED) != ESP_OK) {
        ESP_LOGW(TAG, "AI button setup failed");
    }

    const button_config_t config = {0};
    const button_gpio_config_t gpio = {
        .gpio_num = BSP_BUTTON_BOOT_GPIO, .active_level = BSP_BUTTON_ACTIVE_LEVEL,
        .enable_power_save = true,
    };
    button_handle_t boot;
    if (iot_button_new_gpio_device(&config, &gpio, &boot) != ESP_OK ||
        iot_button_register_cb(boot, BUTTON_PRESS_DOWN, NULL,
                               button_pressed, (void *)BOARD_BOOT_PRESSED) != ESP_OK) {
        ESP_LOGW(TAG, "BOOT button setup failed");
    }
}

unsigned board_io_take_presses(void)
{
    return atomic_exchange(&presses, 0);
}
