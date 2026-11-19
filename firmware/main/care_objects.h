#pragma once

#include <stdint.h>

enum { BEACH_BALL_SIZE = 44, DEW_WIDTH = 36, DEW_HEIGHT = 30, DEW_FLOOR_OFFSET = 11 };

void beach_ball_render(uint32_t *pixels, int angle);
void dew_render(uint32_t *pixels);
