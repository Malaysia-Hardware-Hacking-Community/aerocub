// SPDX-License-Identifier: Apache-2.0
#include "esp_iris.h"
#include "iris_ota_support.h"
#include "nvs_flash.h"

void aerocub_app_main(void);

void app_main(void)
{
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_iris_boot_probe());
    ESP_ERROR_CHECK(nvs_flash_init());
    /* Keep the enter-Vibe-Mode RPC alive even if the pet UI fails. */
    iris_ota_support_start();
    aerocub_app_main();
}
