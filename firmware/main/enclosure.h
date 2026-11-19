#pragma once

#include "lvgl.h"

enum { ENCLOSURE_COUNT = 3, ENCLOSURE_PIXELS = 480 };

typedef struct {
    const char *name;
    const char *landmark;
    const char *thought;
    lv_area_t landmark_area;
    lv_point_t destination;
    lv_point_t spawn;
    int top, bottom;
    int far_left, far_right, near_left, near_right;
    uint32_t ground_shadow;
} enclosure_t;

extern const enclosure_t enclosures[ENCLOSURE_COUNT];

lv_point_t enclosure_ground(const enclosure_t *enclosure, lv_point_t point);
const lv_image_dsc_t *enclosure_image(unsigned index);
