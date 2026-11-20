#pragma once

#include <stdint.h>

enum {
    BLOB_WIDTH = 176,
    BLOB_COMPACT_WIDTH = 120,
    BLOB_HEIGHT = 112,
    BLOB_FEET_Y = 100,
    BLOB_SCALE_ONE = 256,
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
    BLOB_PART_EYES,
    BLOB_PART_MOUTH,
    BLOB_PART_BODY,
    BLOB_PART_ARMS,
    BLOB_PART_HANDS,
    BLOB_PART_FEET,
    BLOB_PART_COLOR,
    BLOB_PART_COUNT,
} blob_part_t;

typedef struct {
    uint8_t choice[BLOB_PART_COUNT];
    // Zero selects the default. Other values are the palette index plus one.
    uint8_t tint[BLOB_PART_COLOR];
    uint8_t metal_parts;
} blob_appearance_t;

enum { BLOB_METAL_MASK = (1u << BLOB_PART_COLOR) - (1u << BLOB_PART_BODY) };

enum { BLOB_PART_MAX_OPTIONS = BLOB_COLOR_COUNT };

typedef struct {
    const char *name;
    unsigned count;
    const char *options[BLOB_PART_MAX_OPTIONS];
} blob_part_options_t;

extern const blob_part_options_t blob_parts[BLOB_PART_COUNT];
extern const uint32_t blob_swatches[BLOB_COLOR_COUNT];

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
    BLOB_LOW,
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
    blob_step_t feet[2];
} blob_pose_t;

void blob_model_render(uint16_t *pixels, blob_pose_t pose, blob_face_t face,
                       const blob_appearance_t *appearance);
// Project into a full or compact RGB565A8 raster at or below BLOB_SCALE_ONE.
void blob_model_render_scaled(uint16_t *pixels, int width, blob_pose_t pose, blob_face_t face,
                              const blob_appearance_t *appearance, unsigned scale);
// Update the latest body buffer and optionally report the sprite pixels to refresh.
void blob_face_render(blob_face_t face, blob_face_bounds_t *bounds);
// Project the held prop from the latest body's feet pivot.
void blob_scoop_center(int scoop, int *x, int *y);
