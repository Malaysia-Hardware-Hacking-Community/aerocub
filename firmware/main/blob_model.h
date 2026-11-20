#pragma once

#include <stdint.h>

enum {
    BLOB_WIDTH = 176,
    BLOB_COMPACT_WIDTH = 120,
    BLOB_HEIGHT = 112,
    BLOB_FEET_Y = 100,
    BLOB_SIT_MAX = 12,
    BLOB_SIT_DROP = 21,
    BLOB_SCOOP_STEPS = 12,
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

typedef enum {
    BLOB_NEUTRAL,
    BLOB_SMILING,
    BLOB_CURIOUS,
    BLOB_ALERT,
    BLOB_SLEEPY,
    BLOB_SAD,
    BLOB_ANGRY,
    BLOB_DISGUSTED,
    BLOB_ANXIOUS,
    BLOB_EXCITED,
} blob_expression_t;

typedef struct {
    blob_expression_t expression;
    int blink, look, mouth; // Closure 0–8, eye shift −3–3, mouth height 0–6.
} blob_face_t;

typedef struct {
    int x1, y1, x2, y2;
} blob_face_bounds_t;

typedef struct {
    int yaw, bank, arm_swing, reach;
    int sit, squash, wave, wave_sway, scoop;
    blob_color_t color;
    blob_step_t feet[2];
} blob_pose_t;

void blob_model_render(uint32_t *pixels, blob_pose_t pose, blob_face_t face);
// Update the latest body buffer and optionally report the sprite pixels to refresh.
void blob_face_render(blob_face_t face, blob_face_bounds_t *bounds);
// Project the held prop from the latest body's feet pivot.
void blob_scoop_center(int scoop, int *x, int *y);
