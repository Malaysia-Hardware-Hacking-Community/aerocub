#include "attention.h"

#include <stdatomic.h>

#include "esp_timer.h"

enum { GAZE_FRESH_MS = 360, GAZE_HOLD_MS = 720, WAVE_MS = 1150 };

static _Atomic uint32_t gaze_sample;
static uint32_t gaze_start, wave_start;
static bool tracking, waved;

void aerocub_report_direct_gaze(bool direct)
{
    const uint32_t stamp = (uint32_t)(esp_timer_get_time() / 1000) + 1;
    atomic_store(&gaze_sample, direct ? stamp : 0);
}

int attention_wave(uint32_t now, bool *started, bool *direct)
{
    *started = false;
    const uint32_t sample = atomic_load(&gaze_sample);
    *direct = sample && (uint32_t)(esp_timer_get_time() / 1000) + 1 - sample <= GAZE_FRESH_MS;
    if (!*direct) {
        tracking = false;
        waved = false;
        return -1;
    }
    if (!tracking) {
        gaze_start = now;
        tracking = true;
    }
    if (!waved) {
        if (now - gaze_start < GAZE_HOLD_MS) {
            return -1;
        }
        wave_start = now;
        waved = true;
        *started = true;
    }
    const uint32_t age = now - wave_start;
    return age < WAVE_MS ? (int)(age * 180 / WAVE_MS) : -1;
}
