#pragma once

#include <stdint.h>

enum {
    BLOB_WIDTH = 176,
    BLOB_HEIGHT = 112,
    BLOB_FEET_Y = 100,
};

typedef struct {
    int x, y, lift;
} blob_step_t;

typedef struct {
    int yaw, bank, arm_swing, reach;
    int recline, wave;
    blob_step_t feet[2];
} blob_pose_t;

void blob_model_render(uint32_t *pixels, blob_pose_t pose);
