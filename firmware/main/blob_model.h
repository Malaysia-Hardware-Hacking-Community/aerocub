#pragma once

#include <stdint.h>

enum {
    BLOB_WIDTH = 176,
    BLOB_HEIGHT = 112,
    BLOB_FEET_Y = 100,
    BLOB_SIT_MAX = 12,
    BLOB_SIT_DROP = 21,
};

typedef struct {
    int x, y, lift;
} blob_step_t;

typedef enum {
    BLOB_AQUA,
    BLOB_MINT,
    BLOB_LILAC,
    BLOB_PEACH,
    BLOB_COLOR_COUNT,
} blob_color_t;

typedef struct {
    int yaw, bank, arm_swing, reach;
    int sit, wave, bite;
    blob_color_t color;
    blob_step_t feet[2];
} blob_pose_t;

void blob_model_render(uint32_t *pixels, blob_pose_t pose);
