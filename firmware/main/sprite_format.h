#pragma once

#include <stddef.h>
#include <stdint.h>

// LVGL RGB565A8 stores each 16-bit color first, followed by the 8-bit alpha plane.
#define SPRITE_WORDS(pixel_count) ((pixel_count) + ((pixel_count) + 1) / 2)

static inline uint8_t *sprite_alpha(uint16_t *pixels, size_t count)
{
    return (uint8_t *)(pixels + count);
}

static inline uint16_t sprite_rgb565(uint32_t red, uint32_t green, uint32_t blue)
{
    return ((red & 0xf8) << 8) | ((green & 0xfc) << 3) | ((blue & 0xf8) >> 3);
}

static inline void sprite_pad_edges(uint16_t *pixels, int width, int height)
{
    const uint8_t *alpha = sprite_alpha(pixels, width * height);
    // LVGL interpolates RGB565 separately from coverage when zooming.
    for (int y = 1; y < height - 1; y++) {
        for (int i = y * width + 1; i < (y + 1) * width - 1; i++) {
            if (alpha[i]) {
                continue;
            }
            int edge = alpha[i - 1] > alpha[i + 1] ? i - 1 : i + 1;
            if (alpha[i - width] > alpha[edge]) {
                edge = i - width;
            }
            if (alpha[i + width] > alpha[edge]) {
                edge = i + width;
            }
            if (alpha[edge]) {
                pixels[i] = pixels[edge];
            }
        }
    }
}
