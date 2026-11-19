#pragma once

#include "sdkconfig.h"

enum {
    PET_LINK_JOINED = 1 << 0,
    PET_LINK_LEFT = 1 << 1,
    PET_LINK_RECEIVED = 1 << 2,
    PET_LINK_SENT = 1 << 3,
};

void pet_link_start(void);
void pet_link_greet(void);
unsigned pet_link_take_events(void);

#if CONFIG_AEROCUB_SIMULATOR
void pet_link_mock_input(char command);
#endif
