#include "attention.h"

#include <stdatomic.h>

#include "esp_timer.h"

enum { GAZE_FRESH_MS = 360, GAZE_HOLD_MS = 720, WAVE_MS = 1150 };

static _Atomic uint32_t gaze_sample, hand_wave;
static uint32_t gaze_start, wave_start, answered_hand;
static bool tracking, waved;

void aerocub_report_direct_gaze(bool direct)
{
    const uint32_t stamp = (uint32_t)(esp_timer_get_time() / 1000) + 1;
    atomic_store(&gaze_sample, direct ? stamp : 0);
}

void aerocub_report_hand_wave(void)
{
    atomic_store(&hand_wave, (uint32_t)(esp_timer_get_time() / 1000) + 1);
}

int attention_wave(uint32_t now, bool *started, bool *direct)
{
    *started = false;
    const uint32_t clock = (uint32_t)(esp_timer_get_time() / 1000) + 1;
    const uint32_t sample = atomic_load(&gaze_sample), hand = atomic_load(&hand_wave);
    // A hand wave counts as attention for one wave and skips the eye-contact hold.
    const bool waved_at = hand && clock - hand <= WAVE_MS;
    *direct = waved_at || (sample && clock - sample <= GAZE_FRESH_MS);
    if (!*direct) {
        tracking = false;
        waved = false;
        return -1;
    }
    if (!tracking) {
        gaze_start = now;
        tracking = true;
    }
    // Each new hand wave after the last reply has finished earns another wave back.
    if (!waved || (waved_at && hand != answered_hand && now - wave_start >= WAVE_MS)) {
        if (!waved_at && now - gaze_start < GAZE_HOLD_MS) {
            return -1;
        }
        answered_hand = hand;
        wave_start = now;
        waved = true;
        *started = true;
    }
    const uint32_t age = now - wave_start;
    return age < WAVE_MS ? (int)(age * 180 / WAVE_MS) : -1;
}
