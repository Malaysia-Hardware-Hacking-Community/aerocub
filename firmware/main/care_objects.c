#include "care_objects.h"
#include "render_math.h"

#include <math.h>

static uint32_t shade(uint32_t color, float nx, float ny, float nz, float seam, float coverage)
{
    const float light = seam * (0.57f + 0.43f * render_max(0.0f, -0.45f * nx + 0.54f * ny + 0.7f * nz));
    const float shine = render_max(0.0f, -0.33f * nx + 0.41f * ny + 0.85f * nz);
    const float shine4 = shine * shine * shine * shine;
    const float gloss = 105.0f * shine4 * shine4 * shine4;
    const uint32_t alpha = 255.0f * render_min(1.0f, coverage);
    const uint32_t red = render_min(255.0f, ((color >> 16) & 255) * light + gloss);
    const uint32_t green = render_min(255.0f, ((color >> 8) & 255) * light + gloss);
    const uint32_t blue = render_min(255.0f, (color & 255) * light + gloss);
    return (alpha << 24) | (red << 16) | (green << 8) | blue;
}

void beach_ball_render(uint32_t *pixels, int angle)
{
    const uint32_t panels[] = {0xFFF4D9, 0xF44954, 0xFFC938, 0xFFF8E7, 0x25A9DB, 0x1CC49F};
    const float radius = BEACH_BALL_SIZE / 2.0f - 1.0f;
    const float spin = (angle + 14) * 0.01745329f;
    const float sin_spin = sinf(spin);
    const float cos_spin = cosf(spin);

    for (int y = 0; y < BEACH_BALL_SIZE; y++) {
        for (int x = 0; x < BEACH_BALL_SIZE; x++, pixels++) {
            const float nx = (x + 0.5f - BEACH_BALL_SIZE / 2.0f) / radius;
            const float ny = (BEACH_BALL_SIZE / 2.0f - y - 0.5f) / radius;
            const float depth = 1.0f - nx * nx - ny * ny;
            if (depth <= 0.0f) {
                *pixels = 0;
                continue;
            }
            const float nz = sqrtf(depth);
            const float tx = nx * cos_spin - nz * sin_spin;
            const float facing = nx * sin_spin + nz * cos_spin;
            const float pole = 0.82f * ny + 0.57f * facing;
            const float around = 0.82f * facing - 0.57f * ny;
            const float opposite = fabsf(around);
            const float diagonal = 1.7320508f * fabsf(tx);
            // Cross the equally spaced panel boundaries using their slopes.
            const int sector = opposite >= diagonal ? 1 : (tx < 0.0f ? 0 : 2);
            const int panel = around < 0.0f ? sector : 5 - sector;
            const uint32_t color = fabsf(pole) > 0.956f ? 0xFFF8E7 : panels[panel];
            const float border = render_min(opposite, 0.5f * fabsf(opposite - diagonal));
            const float seam = border * border < 0.0006852f * (tx * tx + around * around) ? 0.92f : 1.0f;
            *pixels = shade(color, nx, ny, nz, seam, depth * radius / 2.0f);
        }
    }
}

void dew_render(uint32_t *pixels)
{
    for (int y = 0; y < DEW_HEIGHT; y++) {
        const float height = 1.0f - (y + 0.5f) / DEW_HEIGHT;
        const float half_width = 40.0f * sqrtf(height) * (1.0f - height);
        const float ny = (height - 0.34f) * 1.45f;
        const float horizontal = sqrtf(1.0f - ny * ny);
        for (int x = 0; x < DEW_WIDTH; x++, pixels++) {
            const float offset = x + 0.5f - DEW_WIDTH / 2.0f;
            if (fabsf(offset) >= half_width) {
                *pixels = 0;
                continue;
            }
            const float profile = offset / half_width;
            const float nx = horizontal * profile;
            const float nz = horizontal * sqrtf(1.0f - profile * profile);
            const uint32_t green = 146.0f + 80.0f * height;
            const uint32_t blue = 15.0f + 70.0f * height;
            const uint32_t gold = 0xFF0000 | (green << 8) | blue;
            *pixels = shade(gold, nx, ny, nz, 1.0f, half_width - fabsf(offset));
        }
    }
}
