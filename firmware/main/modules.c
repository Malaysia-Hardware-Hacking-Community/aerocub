#include "modules.h"

#include <stdbool.h>

#include "attention.h"
#include "board_io.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "sdkconfig.h"

#if !CONFIG_AEROCUB_SIMULATOR
#include "mosaico_module_interact.h"
#endif

enum { TOAST_POLL_MS = 100, TOAST_HOLD_MS = 1500, MODULE_POLL_MS = 30 };

static const char *TAG = "aerocub_modules";
static lv_obj_t *toast;
static uint32_t toast_seen;

// The top layer sits above every screen, so AI presses show during setup as well as on the pet.
static void update_toast(lv_timer_t *timer)
{
    (void)timer;
    const uint32_t now = lv_tick_get();
    if (board_io_ai_active()) {
        toast_seen = now;
        if (lv_obj_has_flag(toast, LV_OBJ_FLAG_HIDDEN)) {
            ESP_LOGI(TAG, "AI button active");
            lv_obj_remove_flag(toast, LV_OBJ_FLAG_HIDDEN);
        }
    } else if (!lv_obj_has_flag(toast, LV_OBJ_FLAG_HIDDEN) && lv_tick_elaps(toast_seen) >= TOAST_HOLD_MS) {
        lv_obj_add_flag(toast, LV_OBJ_FLAG_HIDDEN);
    }
}

#if !CONFIG_AEROCUB_SIMULATOR
static void interaction_task(void *context)
{
    (void)context;
    mosaico_interact_handle_t board = NULL;
    const esp_err_t opened = mosaico_interact_open(NULL, &board);
    if (opened != ESP_OK) {
        ESP_LOGI(TAG, "Interaction module not found: %s", esp_err_to_name(opened));
        vTaskDelete(NULL);
    }
    mosaico_interact_info_t info = {0};
    mosaico_interact_get_info(board, &info);
    ESP_LOGI(TAG, "Interaction module in slot %d, %s keys", info.slot,
             info.button_mode == MOSAICO_INTERACT_BUTTON_MODE_TOUCH ? "touch" : "GPIO");

    mosaico_interact_inputs_t last = {0};
    int shown = -1;
    for (;;) {
        mosaico_interact_inputs_t in;
        if (mosaico_interact_read_inputs(board, &in) == ESP_OK) {
            // KEY_L is a second AI push-to-talk key; KEY_R acts like BOOT.
            if (in.left_pressed != last.left_pressed) {
                ESP_LOGI(TAG, "module key L %s", in.left_pressed ? "down" : "up");
                board_io_key(BOARD_AI_PRESSED, in.left_pressed);
            }
            if (in.right_pressed && !last.right_pressed) {
                ESP_LOGI(TAG, "module key R");
                board_io_key(BOARD_BOOT_PRESSED, true);
            }
            // shortcut: PIR motion stands in for direct gaze, so the pet waves at someone nearby; use the camera when it lands.
            aerocub_report_direct_gaze(in.motion_detected);
            last = in;
        }
        // Blue while the pet listens, dim green while someone moves nearby, off otherwise.
        const int state = board_io_ai_active() ? 2 : last.motion_detected ? 1 : 0;
        if (state != shown) {
            const mosaico_interact_rgb_t colors[] = {{0, 0, 0}, {0, 40, 0}, {0, 0, 255}};
            if (mosaico_interact_led_fill(board, colors[state]) == ESP_OK) {
                shown = state;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(MODULE_POLL_MS));
    }
}
#endif

void modules_start(void)
{
    toast = lv_label_create(lv_layer_top());
    lv_label_set_text_static(toast, "AI button pressed");
    lv_obj_set_style_text_color(toast, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_bg_color(toast, lv_color_hex(0x1B6FD8), 0);
    lv_obj_set_style_bg_opa(toast, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(toast, 14, 0);
    lv_obj_set_style_pad_ver(toast, 6, 0);
    lv_obj_set_style_radius(toast, 14, 0);
    lv_obj_align(toast, LV_ALIGN_TOP_MID, 0, 40);
    lv_obj_add_flag(toast, LV_OBJ_FLAG_HIDDEN);
    lv_timer_create(update_toast, TOAST_POLL_MS, NULL);

#if !CONFIG_AEROCUB_SIMULATOR
    // Discovery waits up to 1.5 s for the module EEPROM, so it runs off the LVGL task.
    if (xTaskCreate(interaction_task, "aerocub_modules", 4096, NULL, 3, NULL) != pdPASS) {
        ESP_LOGW(TAG, "Interaction module task unavailable");
    }
#endif
}
