#include "blob_model.h"
#include "care_objects.h"
#include "sprite_format.h"

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PIXELS = BLOB_WIDTH * BLOB_HEIGHT, COMPACT_LEFT = (BLOB_WIDTH - BLOB_COMPACT_WIDTH) / 2 };

static uint16_t neutral[SPRITE_WORDS(PIXELS)], sprite[SPRITE_WORDS(PIXELS)], full[SPRITE_WORDS(PIXELS)];
static const blob_appearance_t classic;

static bool same_contact(int offset)
{
    return memcmp(sprite + offset, neutral + offset, (PIXELS - offset) * sizeof(*sprite)) == 0 &&
           memcmp(sprite_alpha(sprite, PIXELS) + offset, sprite_alpha(neutral, PIXELS) + offset,
                  PIXELS - offset) == 0;
}

static void check_dew(void)
{
    uint16_t dew[SPRITE_WORDS(DEW_WIDTH * DEW_HEIGHT)];
    const uint8_t *alpha = sprite_alpha(dew, DEW_WIDTH * DEW_HEIGHT);
    int left = DEW_WIDTH, right = -1, top = DEW_HEIGHT, bottom = -1;
    dew_render(dew);
    for (int y = 0; y < DEW_HEIGHT; y++) {
        for (int x = 0; x < DEW_WIDTH; x++) {
            if (alpha[y * DEW_WIDTH + x]) {
                if (x < left) left = x;
                if (x > right) right = x;
                if (y < top) top = y;
                if (y > bottom) bottom = y;
            }
        }
    }
    assert(left > 0 && right < DEW_WIDTH - 1 && top > 0);
    assert(right - left > bottom - top);
    assert(bottom + 1 == DEW_HEIGHT / 2 + DEW_FLOOR_OFFSET);
}

static void check_bounces(void)
{
    assert(dew_drop_motion(0).lift > 30);
    assert(dew_drop_motion(185).lift == 0);
    assert(dew_drop_motion(218).squash > 20);
    assert(dew_drop_motion(305).lift > dew_drop_motion(450).lift);
    assert(dew_drop_motion(450).lift > 0);
    assert(dew_drop_motion(385).lift == 0);
    assert(dew_drop_motion(800).lift == 0 && dew_drop_motion(800).squash == 0);
    assert(dew_jiggle(33, 31) > 0 && dew_jiggle(100, 31) < 0 && dew_jiggle(400, 31) == 0);

    for (int duration = 240; duration <= 570; duration += 3) {
        for (int peak = 21; peak <= 36; peak++) {
            assert(beach_ball_motion(0, duration, peak).lift == 0);
            assert(beach_ball_motion(duration / 4, duration, peak).lift >= peak - 1);
            const int contact = duration / 2;
            assert(beach_ball_motion(contact, duration, peak).lift == 0);
            assert(beach_ball_motion(contact, duration, peak).squash > 0);
            const int rebound = beach_ball_motion(contact + duration / 8, duration, peak).lift;
            assert(rebound > 0 && rebound <= peak / 4);
            const int final_contact = contact + duration / 4;
            assert(beach_ball_motion(final_contact, duration, peak).lift == 0);
            for (int offset = 0; duration >= 450 && offset < 33; offset++) {
                int last_hop = 0;
                for (int t = final_contact + offset; t < final_contact + duration / 8; t += 33) {
                    const int lift = beach_ball_motion(t, duration, peak).lift;
                    if (lift > last_hop) last_hop = lift;
                }
                assert(last_hop > 0 && last_hop < rebound);
            }
            const care_bounce_t stopped = beach_ball_motion(duration, duration, peak);
            assert(stopped.lift == 0 && stopped.squash == 0);
        }
    }
}

static void check_face_at_scale(blob_pose_t pose, blob_face_t face, const blob_appearance_t *appearance,
                                unsigned scale)
{
    const blob_face_t blink = {.blink = 8, .look = -3};
    blob_model_render_scaled(full, BLOB_WIDTH, pose, face, appearance, scale);
    blob_model_render_scaled(sprite, BLOB_WIDTH, pose, (blob_face_t){0}, appearance, scale);
    memcpy(neutral, sprite, sizeof(neutral));
    blob_face_render(blink, NULL);
    blob_face_bounds_t bounds;
    blob_face_render(face, &bounds);
    assert(memcmp(sprite, full, sizeof(full)) == 0);
    for (int i = 0; i < PIXELS; i++) {
        const int x = i % BLOB_WIDTH;
        assert(sprite_alpha(sprite, PIXELS)[i] == sprite_alpha(neutral, PIXELS)[i]);
        if (scale <= BLOB_SCALE_ONE && !pose.reach && !pose.wave &&
            (x < COMPACT_LEFT || x >= COMPACT_LEFT + BLOB_COMPACT_WIDTH)) {
            assert(sprite_alpha(sprite, PIXELS)[i] == 0);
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

static void check_face(blob_pose_t pose, blob_face_t face, const blob_appearance_t *appearance)
{
    check_face_at_scale(pose, face, appearance, BLOB_SCALE_ONE);
}

static void check_display_scale(void)
{
    const blob_appearance_t metal = {.metal_parts = BLOB_METAL_MASK};
    const unsigned scales[] = {173, 224, BLOB_SCALE_ONE};
    const blob_face_t expression = {.expression = BLOB_SMILING};
    for (unsigned i = 0; i < sizeof(scales) / sizeof(scales[0]); i++) {
        const unsigned scale = scales[i];
        for (int yaw = -135; yaw <= 180; yaw += 45) {
            blob_pose_t pose = {.yaw = yaw, .bank = 4, .feet = {{-7, 4, 0}, {7, -4, 7}}};
            check_face_at_scale(pose, expression, &classic, scale);
            check_face_at_scale(pose, expression, &metal, scale);
            blob_face_bounds_t wide_bounds, compact_bounds;
            blob_face_render(expression, &wide_bounds);
            blob_model_render_scaled(sprite, BLOB_COMPACT_WIDTH, pose, (blob_face_t){0}, &metal, scale);
            blob_face_render(expression, &compact_bounds);
            assert((wide_bounds.x2 < 0 && compact_bounds.x2 < 0) ||
                   (wide_bounds.x1 - COMPACT_LEFT == compact_bounds.x1 &&
                    wide_bounds.x2 - COMPACT_LEFT == compact_bounds.x2 &&
                    wide_bounds.y1 == compact_bounds.y1 && wide_bounds.y2 == compact_bounds.y2));
            for (int y = 0; y < BLOB_HEIGHT; y++) {
                const int compact = y * BLOB_COMPACT_WIDTH;
                const int wide = y * BLOB_WIDTH + COMPACT_LEFT;
                assert(memcmp(sprite + compact, full + wide, BLOB_COMPACT_WIDTH * sizeof(*sprite)) == 0);
                assert(memcmp(sprite_alpha(sprite, BLOB_COMPACT_WIDTH * BLOB_HEIGHT) + compact,
                              sprite_alpha(full, PIXELS) + wide, BLOB_COMPACT_WIDTH) == 0);
            }
            pose.squash = -4;
            pose.wave = 10;
            check_face_at_scale(pose, expression, &classic, scale);
            pose.wave = 0;
            pose.scoop = 2 * BLOB_SCOOP_STEPS;
            int x, y, scaled_x, scaled_y;
            blob_model_render(sprite, pose, expression, &metal);
            blob_scoop_center(pose.scoop, &x, &y);
            blob_model_render_scaled(sprite, BLOB_WIDTH, pose, expression, &metal, scale);
            blob_scoop_center(pose.scoop, &scaled_x, &scaled_y);
            assert(abs(scaled_x - x * (int)scale / BLOB_SCALE_ONE) <= 2);
            assert(abs(scaled_y - y * (int)scale / BLOB_SCALE_ONE) <= 2);
        }
    }
}

static void check_zoom_edges(void)
{
    enum { WIDTH = 5, HEIGHT = 5, COUNT = WIDTH * HEIGHT };
    uint16_t pixels[SPRITE_WORDS(COUNT)] = {[6] = 0x4210, [8] = 0x07ff};
    uint8_t *alpha = sprite_alpha(pixels, COUNT);
    alpha[6] = 96;
    alpha[8] = 255;
    uint8_t opacity[COUNT];
    memcpy(opacity, alpha, COUNT);
    sprite_pad_edges(pixels, WIDTH, HEIGHT);
    assert(memcmp(alpha, opacity, COUNT) == 0);
    assert(pixels[6] == 0x4210 && pixels[8] == 0x07ff);
    assert(pixels[7] == 0x07ff && pixels[11] == 0x4210 && pixels[13] == 0x07ff);
    assert(pixels[12] == 0 && pixels[16] == 0);
}

static void check_resting_shell(void)
{
    const blob_face_t resting = {.expression = BLOB_SLEEPY, .blink = 7};
    for (int squash = 0; squash <= 2; squash++) {
        blob_model_render(sprite, (blob_pose_t){.sit = BLOB_SIT_MAX, .squash = squash}, resting, &classic);
        // The cheek pixels well inside the shell must cover the enclosure behind it.
        for (int y = 44; y < 87; y++) {
            for (int x = BLOB_WIDTH / 2 - 27; x <= BLOB_WIDTH / 2 + 27; x++) {
                assert(sprite_alpha(sprite, PIXELS)[y * BLOB_WIDTH + x]);
            }
        }
    }
}

static void check_appearance(void)
{
    const blob_face_t smile = {.expression = BLOB_SMILING};
    const blob_pose_t front = {0};
    blob_model_render(neutral, front, smile, &classic);
    for (unsigned part = 0; part < BLOB_PART_COUNT; part++) {
        assert(blob_parts[part].count <= BLOB_PART_MAX_OPTIONS);
        blob_appearance_t choice = classic;
        for (unsigned value = 1; value < blob_parts[part].count; value++) {
            choice.choice[part] = value;
            blob_model_render(sprite, front, smile, &choice);
            assert(memcmp(sprite, neutral, sizeof(neutral)) != 0);
        }
        choice.choice[part] = blob_parts[part].count;
        blob_model_render(sprite, front, smile, &choice);
        assert(memcmp(sprite, neutral, sizeof(neutral)) == 0);
    }

    for (int yaw = -165; yaw <= 180; yaw += 15) {
        for (int sit = 0; sit <= BLOB_SIT_MAX; sit += 6) {
            const blob_pose_t stance = {.yaw = yaw, .sit = sit};
            const int contact = (BLOB_FEET_Y - 1) * BLOB_WIDTH;
            blob_model_render(neutral, stance, smile, &classic);
            for (unsigned style = 1; style < blob_parts[BLOB_PART_FEET].count; style++) {
                const blob_appearance_t feet = {.choice[BLOB_PART_FEET] = style};
                blob_model_render(sprite, stance, smile, &feet);
                assert(same_contact(contact));
            }
        }
    }

    for (int scoop = BLOB_SCOOP_STEPS; scoop <= 2 * BLOB_SCOOP_STEPS; scoop++) {
        const blob_pose_t holding = {.scoop = scoop, .squash = 3};
        int x, y;
        blob_model_render(neutral, holding, smile, &classic);
        blob_scoop_center(scoop, &x, &y);
        for (unsigned style = 1; style < blob_parts[BLOB_PART_HANDS].count; style++) {
            const blob_appearance_t hands = {.choice[BLOB_PART_HANDS] = style};
            int new_x, new_y;
            blob_model_render(sprite, holding, smile, &hands);
            blob_scoop_center(scoop, &new_x, &new_y);
            assert(new_x == x && new_y == y);
        }
    }
}

static void check_part_tints(void)
{
    static uint8_t changed[PIXELS];
    const blob_face_t smile = {.expression = BLOB_SMILING};
    const blob_pose_t front = {0};
    blob_model_render(neutral, front, smile, &classic);
    for (unsigned part = 0; part < BLOB_PART_COLOR; part++) {
        blob_appearance_t choice = classic;
        choice.tint[part] = BLOB_PEACH + 1;
        blob_model_render(sprite, front, smile, &choice);
        for (int i = 0; i < PIXELS; i++) {
            if (sprite[i] != neutral[i]) {
                changed[i] |= 1U << part;
            }
        }
        choice.tint[part] = BLOB_COLOR_COUNT + 1;
        blob_model_render(sprite, front, smile, &choice);
        assert(memcmp(sprite, neutral, sizeof(neutral)) == 0);
    }
    for (unsigned part = 0; part < BLOB_PART_COLOR; part++) {
        assert(memchr(changed, 1U << part, sizeof(changed)));
    }

    blob_appearance_t ink = {.tint[BLOB_PART_EYES] = BLOB_LILAC + 1};
    blob_model_render(full, front, smile, &ink);
    ink.tint[BLOB_PART_MOUTH] = BLOB_PEACH + 1;
    blob_model_render(sprite, front, smile, &ink);
    bool mouth_changed = false;
    for (int i = 0; i < PIXELS; i++) {
        if (full[i] != neutral[i]) {
            assert(sprite[i] == full[i]);
        } else if (sprite[i] != full[i]) {
            mouth_changed = true;
        }
    }
    assert(mouth_changed);

    for (unsigned part = BLOB_PART_BODY; part < BLOB_PART_COLOR; part++) {
        ink.tint[part] = BLOB_MINT + 1;
    }
    blob_model_render(neutral, front, smile, &ink);
    ink.choice[BLOB_PART_COLOR] = BLOB_LILAC;
    blob_model_render(sprite, front, smile, &ink);
    assert(memcmp(sprite, neutral, sizeof(neutral)) == 0);
}

static void check_finishes(void)
{
    const blob_pose_t pose = {.yaw = 17, .reach = 8};
    const blob_face_t smile = {.expression = BLOB_SMILING};
    blob_model_render(neutral, pose, smile, &classic);
    for (unsigned part = BLOB_PART_BODY; part < BLOB_PART_COLOR; part++) {
        const blob_appearance_t hybrid = {.metal_parts = 1u << part};
        blob_model_render(sprite, pose, smile, &hybrid);
        assert(memcmp(sprite, neutral, sizeof(neutral)) != 0);
        assert(same_contact((BLOB_FEET_Y - 1) * BLOB_WIDTH) || part == BLOB_PART_FEET);
    }
    blob_model_render(sprite, pose, smile, &classic);
    assert(memcmp(sprite, neutral, sizeof(neutral)) == 0);
    const blob_appearance_t metal = {.metal_parts = BLOB_METAL_MASK};
    const blob_appearance_t hybrid = {.metal_parts = (1u << BLOB_PART_ARMS) | (1u << BLOB_PART_FEET)};
    check_face(pose, smile, &metal);
    check_face(pose, smile, &hybrid);

    for (unsigned style = 0; style < blob_parts[BLOB_PART_BODY].count; style++) {
        blob_appearance_t robot = metal;
        for (unsigned part = 0; part < BLOB_PART_COLOR; part++) {
            robot.choice[part] = style;
        }
        const blob_face_t anxious = {.expression = BLOB_ANXIOUS, .look = 3};
        blob_model_render(neutral, (blob_pose_t){0}, smile, &robot);
        blob_model_render(sprite, (blob_pose_t){0}, anxious, &robot);
        unsigned brow_pixels = 0;
        for (int i = 0; i < 30 * BLOB_WIDTH; i++) {
            if (sprite[i] == sprite_rgb565(0xB9, 0xF9, 0xFF) && neutral[i] != sprite[i]) {
                assert((neutral[i] >> 11) < 10);
                brow_pixels++;
            }
        }
        assert(brow_pixels > 0);
        for (int yaw = -150; yaw <= 180; yaw += 30) {
            blob_pose_t motion = {.yaw = yaw, .bank = 5, .arm_swing = 5, .feet = {{-7, 4, 0}, {7, -4, 8}}};
            check_face(motion, anxious, &robot);
            motion.sit = BLOB_SIT_MAX;
            check_face(motion, (blob_face_t){.expression = BLOB_SLEEPY, .blink = 7}, &robot);
            motion.sit = 0;
            motion.wave = 12;
            check_face(motion, smile, &robot);
            motion.wave = 0;
            motion.scoop = BLOB_SCOOP_STEPS * 2;
            check_face(motion, smile, &robot);
        }
    }
}

int main(void)
{
    const blob_face_t expressions[] = {
        {.blink = 4},
        {.expression = BLOB_SMILING},
        {.expression = BLOB_CURIOUS, .look = 3},
        {.expression = BLOB_ALERT, .look = -3},
        {.expression = BLOB_SLEEPY, .blink = 7},
        {.expression = BLOB_SAD},
        {.expression = BLOB_ANGRY},
        {.expression = BLOB_DISGUSTED, .look = -2},
        {.expression = BLOB_ANXIOUS, .look = 3},
        {.expression = BLOB_EXCITED},
        {.expression = BLOB_LOW},
    };
    const blob_appearance_t lilac = {.choice[BLOB_PART_COLOR] = BLOB_LILAC};
    const blob_appearance_t round = {.choice = {2, 2, 1, 2, 1, 2, BLOB_MINT},
                                     .tint = {3, 4, 2, 4, 3, 1}};
    const blob_appearance_t pear = {.choice = {1, 1, 2, 1, 2, 1, BLOB_PEACH},
                                    .tint = {2, 1, 3, 1, 4, 2}};
    for (int yaw = -165; yaw <= 180; yaw += 15) {
        for (int sit = 0; sit <= BLOB_SIT_MAX; sit += 6) {
            for (int bank = -5; bank <= 5; bank += 5) {
                blob_pose_t pose = {
                    .yaw = yaw, .bank = bank, .sit = sit, .squash = 2,
                    .arm_swing = 5,
                    .feet = {{-7, 4, 0}, {7, -4, 8}},
                };
                for (unsigned i = 0; i < sizeof(expressions) / sizeof(*expressions); i++) {
                    check_face(pose, expressions[i], &lilac);
                }
                check_face(pose, expressions[8], &round);
                check_face(pose, expressions[8], &pear);
                pose.wave = 12;
                pose.wave_sway = 4;
                check_face(pose, expressions[1], &round);
                pose.wave = 0;
                pose.wave_sway = 0;
                pose.scoop = BLOB_SCOOP_STEPS * 2;
                check_face(pose, expressions[1], &pear);
                pose.scoop = 0;
                pose.squash = -4;
                check_face(pose, (blob_face_t){.expression = BLOB_EXCITED}, &round);
            }
        }
    }

    const blob_pose_t stance = {.feet = {{0, 2, 0}, {0, -4, 6}}};
    const int contact = (BLOB_FEET_Y - 1) * BLOB_WIDTH;
    blob_model_render(neutral, stance, (blob_face_t){0}, &classic);
    blob_pose_t leaning = stance;
    leaning.bank = 5;
    blob_model_render(sprite, leaning, (blob_face_t){0}, &classic);
    assert(same_contact(contact));

    int x, low, high;
    leaning.bank = 0;
    leaning.scoop = BLOB_SCOOP_STEPS;
    leaning.squash = 7;
    blob_model_render(sprite, leaning, (blob_face_t){0}, &classic);
    blob_scoop_center(leaning.scoop, &x, &low);
    assert(x == 0 && low < 0 && low > -15);
    leaning.scoop = BLOB_SCOOP_STEPS * 2;
    blob_model_render(sprite, leaning, (blob_face_t){0}, &classic);
    blob_scoop_center(leaning.scoop, &x, &high);
    assert(x == 0 && high < low - 20);
    assert(same_contact(contact));
    check_resting_shell();
    check_appearance();
    check_part_tints();
    check_finishes();
    check_display_scale();
    check_zoom_edges();
    check_dew();
    check_bounces();

    puts("Face refresh, appearance options, sprite bounds, foot contact, dew grip, and prop bounce checks passed.");
    return 0;
}
