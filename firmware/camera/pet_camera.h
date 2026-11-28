#pragma once

#include <stdbool.h>
#include "lvgl.h"
#ifdef __cplusplus
extern "C" {
#endif
int pet_usb_console_start(void);
void pet_camera_start(void (*report_face)(bool), void (*report_wave)(void));
void pet_camera_bind_preview(lv_obj_t *screen, lv_obj_t *button);
#ifdef __cplusplus
}
#endif
