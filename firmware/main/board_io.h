#pragma once

enum {
    BOARD_AI_PRESSED = 1,
    BOARD_BOOT_PRESSED = 2,
};

void board_io_start(void);
unsigned board_io_take_presses(void);
