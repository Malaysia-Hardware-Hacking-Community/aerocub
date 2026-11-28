#pragma once

#include <stdbool.h>

enum {
    BOARD_AI_PRESSED = 1,
    BOARD_BOOT_PRESSED = 2,
    BOARD_VOICE_LISTENING = 4,
    BOARD_VOICE_THINKING = 8,
    BOARD_VOICE_ERROR = 16,
};

void board_io_start(void);
unsigned board_io_take_presses(void);
// Feeds an add-on module key through the same path as the onboard AI and BOOT buttons.
void board_io_key(unsigned key, bool down);
// True while the AI button is held or its audio check or voice capture is running.
bool board_io_ai_active(void);
char board_voice_input(char byte);
bool board_voice_timed_out(void);
void board_voice_set_snapshot(const char *text);
const char *board_voice_text(void);
#if AEROCUB_LOCAL_VOICE
char board_voice_take_local_reply(void);
#endif
