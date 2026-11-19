#include "blob_model.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { PIXELS = BLOB_WIDTH * BLOB_HEIGHT, COMPACT_LEFT = (BLOB_WIDTH - BLOB_COMPACT_WIDTH) / 2 };

static uint32_t neutral[PIXELS], sprite[PIXELS], full[PIXELS];

static void check_face(blob_pose_t pose, blob_face_t face)
{
    const blob_face_t blink = {.blink = 8, .look = -3};
    blob_model_render(full, pose, face);
    blob_model_render(sprite, pose, (blob_face_t){0});
    memcpy(neutral, sprite, sizeof(neutral));
    blob_face_render(blink, NULL);
    blob_face_bounds_t bounds;
    blob_face_render(face, &bounds);
    assert(memcmp(sprite, full, sizeof(full)) == 0);
    for (int i = 0; i < PIXELS; i++) {
        const int x = i % BLOB_WIDTH;
        assert((sprite[i] >> 24) == (neutral[i] >> 24));
        if (!pose.reach && !pose.wave && (x < COMPACT_LEFT || x >= COMPACT_LEFT + BLOB_COMPACT_WIDTH)) {
            assert(sprite[i] >> 24 == 0);
        }
    }
    if (pose.yaw == 0) {
        assert(memcmp(sprite, neutral, sizeof(neutral)) != 0);
    } else if (pose.yaw == 180) {
        assert(memcmp(sprite, neutral, sizeof(neutral)) == 0);
    }
    blob_face_render((blob_face_t){0}, &bounds);
    for (int i = 0; i < PIXELS; i++) {
        if (sprite[i] != full[i]) {
            const int x = i % BLOB_WIDTH, y = i / BLOB_WIDTH;
            assert(x >= bounds.x1 && x <= bounds.x2 && y >= bounds.y1 && y <= bounds.y2);
        }
    }
    assert(memcmp(sprite, neutral, sizeof(neutral)) == 0);
}

int main(void)
{
    const blob_face_t expressions[] = {
        {.blink = 4},
        {.expression = BLOB_SMILING},
        {.expression = BLOB_CURIOUS, .look = 3},
        {.expression = BLOB_ALERT, .look = -3},
        {.expression = BLOB_SLEEPY, .mouth = 6},
    };
    for (int yaw = -165; yaw <= 180; yaw += 15) {
        for (int sit = 0; sit <= BLOB_SIT_MAX; sit += 6) {
            for (int bank = -5; bank <= 5; bank += 5) {
                blob_pose_t pose = {
                    .yaw = yaw, .bank = bank, .sit = sit, .squash = 2,
                    .arm_swing = 5, .color = BLOB_LILAC,
                    .feet = {{-7, 4, 0}, {7, -4, 8}},
                };
                for (unsigned i = 0; i < sizeof(expressions) / sizeof(*expressions); i++) {
                    check_face(pose, expressions[i]);
                }
                pose.wave = 12;
                pose.wave_sway = 4;
                check_face(pose, expressions[1]);
            }
        }
    }

    const blob_pose_t stance = {.feet = {{0, 2, 0}, {0, -4, 6}}};
    const int contact = (BLOB_FEET_Y - 1) * BLOB_WIDTH;
    blob_model_render(neutral, stance, (blob_face_t){0});
    blob_pose_t leaning = stance;
    leaning.bank = 5;
    blob_model_render(sprite, leaning, (blob_face_t){0});
    assert(memcmp(neutral + contact, sprite + contact, (PIXELS - contact) * sizeof(*sprite)) == 0);

    puts("Face refresh, sprite bounds, occlusion, and planted-foot checks passed.");
    return 0;
}
