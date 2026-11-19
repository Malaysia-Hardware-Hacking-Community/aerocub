#pragma once

#include <stdbool.h>
#include <stdint.h>

// Call from the gaze estimator for each frame, including false on loss or uncertainty.
void aerocub_report_direct_gaze(bool direct);

// Returns the current wave phase in degrees, or -1 when no wave is active.
int attention_wave(uint32_t now, bool *started, bool *direct);
