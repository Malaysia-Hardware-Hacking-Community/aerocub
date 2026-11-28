#pragma once

#include <stdint.h>

typedef enum {
    PET_SFX_NONE = 0,
    PET_SFX_HAPPY,
    PET_SFX_CURIOUS,
    PET_SFX_ANGRY,
    PET_SFX_FEED,
    PET_SFX_PLAY_BOUNCE,
    PET_SFX_PLAY_RETURN,
    PET_SFX_PLAY_STOP,
    PET_SFX_CLEAN,
    PET_SFX_WAVE,
    PET_SFX_REPLY,
    PET_SFX_ERROR,
    PET_SFX_STARTUP,
    PET_SFX_TAP,
    PET_SFX_MENU_OPEN,
    PET_SFX_MENU_CLOSE,
    PET_SFX_CONFIRM,
    PET_SFX_RIPPLE,
    PET_SFX_YAWN,
    PET_SFX_THROW,
    PET_SFX_CRUNCH,
    PET_SFX_ASTONISHED,  // recorded clip, assets/astonished.pcm
    PET_SFX_RECORD,      // AI button press: voice capture starts
    PET_SFX_COUNT,
} pet_sfx_t;

// Queue a short Frutiger Aero sound effect for asynchronous playback on the audio worker.
// Safe to call from LVGL/UI callbacks; ignored while push-to-talk voice capture is active.
void pet_sfx_play(pet_sfx_t sfx);

// Total clip length in milliseconds, or 0 for PET_SFX_NONE / invalid IDs.
unsigned pet_sfx_duration_ms(pet_sfx_t sfx);

// Stateless fixed-point PCM renderer (interleaved signed 16-bit samples).
void pet_sfx_render(pet_sfx_t sfx, int16_t *pcm, unsigned start_frame, unsigned frames,
                    unsigned sample_rate, unsigned channels);
