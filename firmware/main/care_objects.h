#pragma once

#include <stdint.h>

enum { BEACH_BALL_SIZE = 44, DEW_WIDTH = 36, DEW_HEIGHT = 30, DEW_FLOOR_OFFSET = 11 };

typedef struct {
    int lift;
    int squash; // Percent shorter, with negative values for stretch.
} care_bounce_t;

care_bounce_t beach_ball_motion(int elapsed, int duration, int peak);
care_bounce_t dew_drop_motion(int elapsed);
int dew_jiggle(int elapsed, int amplitude);
void beach_ball_render(uint32_t *pixels, int angle);
void dew_render(uint32_t *pixels);
