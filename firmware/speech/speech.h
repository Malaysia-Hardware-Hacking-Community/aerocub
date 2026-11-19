#pragma once

#include <stdint.h>

// The audio task owns the recognizer. Each input frame is 16 kHz mono PCM.
int speech_init(int max_samples);
void speech_reset(void);
char speech_detect(int16_t *pcm);
