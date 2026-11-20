#include "care_objects.h"
#include "render_math.h"
#include "sprite_format.h"

#include <math.h>
#include <stdlib.h>

static int bounce_arc(int elapsed, int flight, int peak)
{
    if (elapsed <= 0 || elapsed >= flight) {
        return 0;
    }
    const int span = flight * flight;
    return (4 * peak * elapsed * (flight - elapsed) + span / 2) / span;
}

static int impact(int elapsed, int width, int peak)
{
    const int remaining = width - abs(elapsed);
    return remaining > 0 ? peak * remaining / width : 0;
}

care_bounce_t beach_ball_motion(int elapsed, int duration, int peak)
{
    // Constant gravity with half the flight time left after each bounce.
    const int first = duration / 2;
    const int second = duration / 4;
    const int third = duration / 8;
    const int last_peak = peak / 16 > 2 ? peak / 16 : 2;
    return (care_bounce_t){
        .lift = bounce_arc(elapsed, first, peak) +
                bounce_arc(elapsed - first, second, peak / 4) +
                bounce_arc(elapsed - first - second, third, last_peak),
        .squash = impact(elapsed - first, 32, 16) +
                  impact(elapsed - first - second, 28, 8) +
                  impact(elapsed - first - second - third, 24, 4),
    };
}

int dew_jiggle(int elapsed, int amplitude)
{
    enum { JIGGLE_MS = 400 };
    if (elapsed <= 0 || elapsed >= JIGGLE_MS) {
        return 0;
    }
    const float decay = (JIGGLE_MS - elapsed) / (float)JIGGLE_MS;
    return (int)(amplitude * decay * decay * sinf(elapsed * 0.042f));
}

care_bounce_t dew_drop_motion(int elapsed)
{
    enum { FALL = 185, REBOUND = 225, SECOND_IMPACT = 385, SECOND_REBOUND = 405 };
    if (elapsed < FALL) {
        return (care_bounce_t){
            .lift = 38 * (FALL * FALL - elapsed * elapsed) / (FALL * FALL),
            .squash = -13 * elapsed / FALL,
        };
    }
    return (care_bounce_t){
        .lift = bounce_arc(elapsed - REBOUND, SECOND_IMPACT - REBOUND, 9) +
                bounce_arc(elapsed - SECOND_REBOUND, 90, 3),
        .squash = dew_jiggle(elapsed - FALL, 36) + dew_jiggle(elapsed - SECOND_IMPACT, 20),
    };
}

static uint16_t shade(uint32_t color, float nx, float ny, float nz, float seam, float coverage, uint8_t *alpha)
{
    const float light = seam * (0.57f + 0.43f * render_max(0.0f, -0.45f * nx + 0.54f * ny + 0.7f * nz));
    const float shine = render_max(0.0f, -0.33f * nx + 0.41f * ny + 0.85f * nz);
    const float shine4 = shine * shine * shine * shine;
    const float gloss = 105.0f * shine4 * shine4 * shine4;
    *alpha = 255.0f * render_min(1.0f, coverage);
    const uint32_t red = render_min(255.0f, ((color >> 16) & 255) * light + gloss);
    const uint32_t green = render_min(255.0f, ((color >> 8) & 255) * light + gloss);
    const uint32_t blue = render_min(255.0f, (color & 255) * light + gloss);
    return sprite_rgb565(red, green, blue);
}

void beach_ball_render(uint16_t *pixels, int angle)
{
    uint8_t *alpha = sprite_alpha(pixels, BEACH_BALL_SIZE * BEACH_BALL_SIZE);
    const uint32_t panels[] = {0xFFF4D9, 0xF44954, 0xFFC938, 0xFFF8E7, 0x25A9DB, 0x1CC49F};
    const float radius = BEACH_BALL_SIZE / 2.0f - 1.0f;
    const float spin = (angle + 14) * 0.01745329f;
    const float sin_spin = sinf(spin);
    const float cos_spin = cosf(spin);

    for (int y = 0; y < BEACH_BALL_SIZE; y++) {
        for (int x = 0; x < BEACH_BALL_SIZE; x++, pixels++, alpha++) {
            const float nx = (x + 0.5f - BEACH_BALL_SIZE / 2.0f) / radius;
            const float ny = (BEACH_BALL_SIZE / 2.0f - y - 0.5f) / radius;
            const float depth = 1.0f - nx * nx - ny * ny;
            if (depth <= 0.0f) {
                *pixels = 0;
                *alpha = 0;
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
            *pixels = shade(color, nx, ny, nz, seam, depth * radius / 2.0f, alpha);
        }
    }
}

void dew_render(uint16_t *pixels)
{
    uint8_t *alpha = sprite_alpha(pixels, DEW_WIDTH * DEW_HEIGHT);
    for (int y = 0; y < DEW_HEIGHT; y++) {
        const float dy = DEW_HEIGHT / 2.0f - y - 0.5f;
        for (int x = 0; x < DEW_WIDTH; x++, pixels++, alpha++) {
            const float dx = x + 0.5f - DEW_WIDTH / 2.0f;
            const float nx = (0.998f * dx + 0.06f * dy) / 15.5f;
            const float bend = 0.97f * nx * nx - 0.2f;
            const float ny = ((0.998f * dy - 0.06f * dx) / 9.5f - bend) / (1.0f + 0.15f * nx);
            const float depth = 1.0f - nx * nx - ny * ny;
            if (depth <= 0) {
                *pixels = 0;
                *alpha = 0;
                continue;
            }
            const float nz = sqrtf(depth);
            const float rim = 1.0f - nz;
            const float transmitted = rim * render_max(0.0f, -ny) * (0.7f + 0.3f * nx);
            const uint32_t green = 167.0f + 39.0f * ny + 21.0f * rim + 57.0f * transmitted;
            const uint32_t blue = 33.0f + 19.0f * ny + 22.0f * rim + 30.0f * transmitted;
            *pixels = shade(0xFF0000 | (green << 8) | blue, nx, ny, nz, 1.0f, depth * 5.0f, alpha);
        }
    }
}
