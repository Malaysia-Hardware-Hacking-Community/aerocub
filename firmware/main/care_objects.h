#pragma once

#include <stdint.h>

enum { BEACH_BALL_SIZE = 44, DEW_WIDTH = 32, DEW_HEIGHT = 40 };

void beach_ball_render(uint32_t *pixels, int angle);
void dew_render(uint32_t *pixels);
