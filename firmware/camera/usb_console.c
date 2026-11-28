#include <fcntl.h>
#include "esp_check.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "tinyusb_cdc_acm.h"
#include "tinyusb_console.h"
#include "vfs_tinyusb.h"
#include "pet_camera.h"

int pet_usb_console_start(void)
{
    const tinyusb_config_t usb = TINYUSB_DEFAULT_CONFIG();
    const tinyusb_config_cdcacm_t cdc = {0};
    if (tinyusb_driver_install(&usb) != ESP_OK ||
        tinyusb_cdcacm_init(&cdc) != ESP_OK ||
        tinyusb_console_init(TINYUSB_CDC_ACM_0) != ESP_OK) {
        ESP_LOGE("aerocub", "USB-C console initialization failed");
        return -1;
    }
    esp_vfs_tusb_cdc_set_tx_line_endings(ESP_LINE_ENDINGS_LF);
    esp_vfs_tusb_cdc_set_rx_line_endings(ESP_LINE_ENDINGS_LF);
    // The TinyUSB VFS read returns immediately when its RX FIFO is empty.
    return open(VFS_TUSB_PATH_DEFAULT, O_RDWR);
}
