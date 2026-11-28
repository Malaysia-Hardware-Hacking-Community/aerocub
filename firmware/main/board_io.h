#pragma once

#include <stdbool.h>

enum {
    BOARD_AI_PRESSED = 1,
    BOARD_BOOT_PRESSED = 2,
    BOARD_VOICE_LISTENING = 4,
    BOARD_VOICE_THINKING = 8,
    BOARD_VOICE_ERROR = 16,
};

void board_io_start(int output_fd);
// Plays raw mono 16 kHz int16 PCM from fd on the speaker until the stream ends.
void board_speaker_play(int fd);
unsigned board_io_take_presses(void);
char board_voice_input(char byte);
bool board_voice_timed_out(void);
void board_voice_set_snapshot(const char *text);
const char *board_voice_text(void);
#if AEROCUB_LOCAL_VOICE
char board_voice_take_local_reply(void);
#endif
