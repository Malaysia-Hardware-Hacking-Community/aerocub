#pragma once

#include <stdbool.h>
#include <stdint.h>

// Call from the gaze estimator for each frame, including false on loss or uncertainty.
void aerocub_report_direct_gaze(bool direct);

// Call from the hand detector when it sees a side-to-side wave.
void aerocub_report_hand_wave(void);

// Returns the current wave phase in degrees, or -1 when no wave is active.
int attention_wave(uint32_t now, bool *started, bool *direct);
