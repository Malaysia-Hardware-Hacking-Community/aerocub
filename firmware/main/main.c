#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <fcntl.h>
#include <unistd.h>

#include "attention.h"
#include "blob_model.h"
#include "board_io.h"
#include "care_objects.h"
#include "bsp/esp_mosaico.h"
#include "enclosure.h"
#include "esp_log.h"
#include "esp_random.h"
#include "lvgl.h"
#if AEROCUB_PET_LINK
#include "pet_link.h"
#endif

#if CONFIG_AEROCUB_SIMULATOR
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static bool simulator_frame_open;

static esp_err_t simulator_draw(lv_display_t *display, esp_lcd_panel_handle_t panel,
                                 int left, int top, int right, int bottom,
                                 const void *color_map, void *context)
{
    (void)display;
    (void)context;
    if (!simulator_frame_open) {
        simulator_frame_open = true;
        (void)write(STDOUT_FILENO, "\x1e\n", 2);
    }
    // shortcut: nudge one pixel in the mutable LVGL buffer until esp32sim stops parsing RGB565 as QSPI headers.
    uint8_t *pixels = (uint8_t *)color_map;
    if (pixels[0] == 0x02 || pixels[0] == 0x32) {
        pixels[0] ^= 0x08;
    }
    return esp_lcd_panel_draw_bitmap(panel, left, top, right, bottom, color_map);
}

static void simulator_refresh_done(lv_event_t *event)
{
    (void)event;
    // Drain queued pixels without sending a display command before publishing the frame boundary.
    if (simulator_frame_open && esp_lcd_panel_io_tx_param(bsp_display_get_panel_io(), -1, NULL, 0) == ESP_OK) {
        (void)write(STDOUT_FILENO, "\x1f\n", 2);
        simulator_frame_open = false;
    }
}
#endif

static const char *TAG = "aerocub";
static bool console_ready;
static lv_timer_t *motion_timer;

enum {
    SHADOW_W = 68,
    SHADOW_H = 14,
    PROGRESS_MAX = 1024,
    PET_REACTION_MS = 520,
    PET_DISTRESS_MS = 1100,
    PET_TAP_CHAIN_MS = 500,
    REST_MS = 3500,
    CARE_MS = 1100,
    BALL_CONTACT_MS = 100,
    BALL_FLOOR = BEACH_BALL_SIZE - 1,
    MOTION_MS = 33,
    PLAY_MOTION_MS = 25,
    DEW_REACH_MS = 150,
    DEW_GRASP_MS = 380,
    DEW_SIP_MS = 640,
    DEW_FINISH_MS = 900,
    NEEDS_MINUTE_MS = 60000,
    WASH_BUBBLES = 3,
    DISPLAY_REFRESH_MS = 12,
    TOUCH_POLL_MS = 8,
    THOUGHT_MS = 2800,
    VOICE_THOUGHT_MS = 5500,
    COMPACT_BLOB_OFFSET = (BLOB_WIDTH - BLOB_COMPACT_WIDTH) / 2,
};

typedef enum {
    CARE_NONE,
    CARE_FEED,
    CARE_PLAY,
    CARE_CLEAN,
} care_action_t;

typedef enum {
    BALL_OUTBOUND,
    BALL_CHASING,
    BALL_RETURNING,
    BALL_READY,
} ball_phase_t;

// LVGL requires a full final stride after the cropped image's starting offset.
static _Alignas(LV_DRAW_BUF_ALIGN) uint32_t blob_pixels[BLOB_WIDTH * BLOB_HEIGHT + COMPACT_BLOB_OFFSET];
static _Alignas(LV_DRAW_BUF_ALIGN) uint32_t ball_pixels[BEACH_BALL_SIZE * BEACH_BALL_SIZE];
static _Alignas(LV_DRAW_BUF_ALIGN) uint32_t dew_pixels[DEW_WIDTH * DEW_HEIGHT];
static _Alignas(LV_DRAW_BUF_ALIGN) uint8_t shadow_pixels[SHADOW_W * SHADOW_H];

static const lv_image_dsc_t blob_image = {
    .header = {
        .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_ARGB8888,
        .w = BLOB_WIDTH, .h = BLOB_HEIGHT, .stride = BLOB_WIDTH * 4,
    },
    .data_size = BLOB_WIDTH * BLOB_HEIGHT * sizeof(*blob_pixels),
    .data = (const uint8_t *)blob_pixels,
};

// Keep the same raster stride while skipping transparent columns around the normal pose.
static const lv_image_dsc_t compact_blob_image = {
    .header = {
        .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_ARGB8888,
        .w = BLOB_COMPACT_WIDTH, .h = BLOB_HEIGHT, .stride = BLOB_WIDTH * 4,
    },
    .data_size = sizeof(blob_pixels) - COMPACT_BLOB_OFFSET * sizeof(*blob_pixels),
    .data = (const uint8_t *)(blob_pixels + COMPACT_BLOB_OFFSET),
};

static const lv_image_dsc_t shadow_image = {
    .header = {
        .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_A8,
        .w = SHADOW_W, .h = SHADOW_H, .stride = SHADOW_W,
    },
    .data_size = sizeof(shadow_pixels),
    .data = shadow_pixels,
};

static const lv_image_dsc_t ball_image = {
    .header = {
        .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_ARGB8888,
        .w = BEACH_BALL_SIZE, .h = BEACH_BALL_SIZE, .stride = BEACH_BALL_SIZE * 4,
    },
    .data_size = sizeof(ball_pixels), .data = (const uint8_t *)ball_pixels,
};

static const lv_image_dsc_t dew_image = {
    .header = {
        .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_ARGB8888,
        .w = DEW_WIDTH, .h = DEW_HEIGHT, .stride = DEW_WIDTH * 4,
    },
    .data_size = sizeof(dew_pixels), .data = (const uint8_t *)dew_pixels,
};

static struct {
    lv_obj_t *scene;
    lv_obj_t *tabs[ENCLOSURE_COUNT];
    unsigned index;
} habitat;

static const struct {
    const char *name;
    uint32_t swatch;
} pet_colors[BLOB_COLOR_COUNT] = {
    [BLOB_AQUA] = {"Aqua", 0x88E3F0},
    [BLOB_MINT] = {"Mint", 0xA5EBC4},
    [BLOB_LILAC] = {"Lilac", 0xDAC2F1},
    [BLOB_PEACH] = {"Peach", 0xFFC6AA},
};

static struct {
    lv_obj_t *palette;
    lv_obj_t *swatch;
    lv_obj_t *selected;
    blob_color_t color;
} appearance;

static struct {
    lv_obj_t *menu, *status, *food, *prop_shadow, *play_label;
    lv_obj_t *bubbles[WASH_BUBBLES];
    lv_point_t dew;
    care_action_t action;
    uint32_t started, needs_tick, dew_dropped;
    int hunger, happiness, bond, cleanliness;
} care = { .hunger = 20, .happiness = 75, .cleanliness = 100 };

static struct {
    lv_obj_t *image;
    lv_point_t position, from, target, home, curve;
    uint32_t roll_start, roll_ms;
    int spin, drawn_spin, radius, bounce_peak;
    ball_phase_t phase;
} play = { .drawn_spin = 360 };

static struct {
    lv_obj_t *image;
    lv_obj_t *shadow;
    lv_obj_t *bubble;
    lv_obj_t *bubble_tail;
    lv_point_t position, origin, target, last_tap;
    blob_pose_t pose;
    blob_face_t face;
    blob_expression_t reaction, need_pose;
    uint32_t phase_start, travel_ms, pause_ms, reaction_start, rest_start, bubble_start, bubble_ms, tap_at;
    uint32_t pet_touch_at, need_pose_start;
    int scale, energy, sit, distance, heading, step_length;
    int walks_until_sit, pet_touches;
    bool pose_drawn, happy, exploring, resting, dashing, waving, tapped, voice_active;
} pet = { .energy = 76 };

static const enclosure_t *current_enclosure(void)
{
    return &enclosures[habitat.index];
}

static int scale_at(int y)
{
    const enclosure_t *place = current_enclosure();
    return 173 + (y - place->top) * 96 / (place->bottom - place->top);
}

static void set_thought(const char *text, uint32_t now, uint32_t duration)
{
    lv_label_set_text_static(pet.bubble, text);
    lv_obj_remove_flag(pet.bubble, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(pet.bubble_tail, LV_OBJ_FLAG_HIDDEN);
    lv_obj_update_layout(pet.bubble);
    pet.bubble_start = now;
    pet.bubble_ms = duration;
}

static void show_thought(const char *text, uint32_t now)
{
    if (pet.bubble_ms == THOUGHT_MS || lv_tick_elaps(pet.bubble_start) >= pet.bubble_ms) {
        set_thought(text, now, THOUGHT_MS);
    }
}

static void react(blob_expression_t expression, uint32_t now)
{
    pet.reaction = expression;
    pet.reaction_start = now;
}

static blob_expression_t active_reaction(uint32_t now)
{
    const uint32_t duration = pet.reaction >= BLOB_SAD ? PET_DISTRESS_MS : PET_REACTION_MS;
    return now - pet.reaction_start < duration ? pet.reaction : BLOB_NEUTRAL;
}

static blob_expression_t unmet_need(void)
{
    if (care.cleanliness <= 45) {
        return BLOB_DISGUSTED;
    }
    return care.hunger >= 65 ? BLOB_SAD : BLOB_NEUTRAL;
}

static blob_expression_t mood_at(uint32_t now)
{
    const blob_expression_t reaction = active_reaction(now);
    if (care.action == CARE_PLAY) {
        if (reaction == BLOB_ANXIOUS) {
            return reaction;
        }
        return play.phase == BALL_READY || play.phase == BALL_OUTBOUND ? BLOB_EXCITED : BLOB_ALERT;
    }
    if (care.action == CARE_FEED) {
        return pet.travel_ms || now - care.started < DEW_SIP_MS ? BLOB_ALERT : BLOB_SMILING;
    }
    if (care.action == CARE_CLEAN) {
        return BLOB_SMILING;
    }
    if (reaction != BLOB_NEUTRAL) {
        return reaction;
    }
    if (pet.resting || pet.energy <= 24) {
        return BLOB_SLEEPY;
    }
    return unmet_need();
}

static void answer_voice(char intent, uint32_t now)
{
    pet.voice_active = false;
    static char place[48];
    const char *reply;
    switch (intent) {
        case 'G': reply = "Hi! Good to see you."; break;
        case 'M': {
            switch (mood_at(now)) {
                case BLOB_SLEEPY: reply = "I'm feeling sleepy."; break;
                case BLOB_SAD: reply = "I'm feeling a little low."; break;
                case BLOB_ANGRY: reply = "I need a little space."; break;
                case BLOB_DISGUSTED: reply = "Ugh, I could use a bath."; break;
                case BLOB_ANXIOUS: reply = "I'm a little on edge."; break;
                case BLOB_EXCITED: reply = "I'm excited to play!"; break;
                case BLOB_SMILING: reply = "I'm feeling happy!"; break;
                case BLOB_CURIOUS: reply = "I'm feeling curious."; break;
                case BLOB_ALERT: reply = "I'm paying attention."; break;
                default: reply = care.happiness >= 75 ? "I'm feeling happy!" : "I'm feeling curious."; break;
            }
            break;
        }
        case 'N':
            reply = care.hunger >= 60 ? "I'd love a golden dew." :
                    pet.energy <= 24 ? "I could use a nap." :
                    care.cleanliness <= 45 ? "I'd like a bath." : "Let's play together!";
            break;
        case 'H': reply = care.hunger >= 60 ? "Yes, a golden dew please!" : "I'm full for now."; break;
        case 'E': reply = pet.energy <= 24 ? "Yes, I need a rest." : "I have energy to spare!"; break;
        case 'P': reply = pet.energy <= 12 ? "Can we play after a nap?" : "Yes! Tap Play in Care."; break;
        case 'B': reply = care.cleanliness <= 45 ? "Yes, a bath sounds nice." : "I'm nice and clean."; break;
        case 'L':
            snprintf(place, sizeof(place), "I'm in %s.", current_enclosure()->name);
            reply = place;
            break;
        case 'O':
            react(BLOB_ANXIOUS, now);
            reply = "The voice relay timed out.";
            break;
        default:
            react(BLOB_ANXIOUS, now);
            reply = "I didn't catch that. Try again?";
            break;
    }
    set_thought(reply, now, VOICE_THOUGHT_MS);
#if CONFIG_AEROCUB_SIMULATOR
    ESP_LOGI(TAG, "voice: reply %s", reply);
#endif
}

static void draw_pet(blob_pose_t pose, blob_face_t face)
{
    pose.color = appearance.color;
    const lv_image_dsc_t *sprite = pose.reach || pose.wave ? &blob_image : &compact_blob_image;
    if (lv_image_get_src(pet.image) != sprite) {
        lv_image_set_src(pet.image, sprite);
        lv_image_set_pivot(pet.image, sprite->header.w / 2, BLOB_FEET_Y);
    }
    pet.scale = scale_at(pet.position.y);
    lv_image_set_scale(pet.shadow, pet.scale);
    lv_obj_set_pos(pet.shadow, pet.position.x - SHADOW_W / 2 + 2,
                   pet.position.y - SHADOW_H / 2);
    lv_obj_set_pos(pet.image, pet.position.x - sprite->header.w / 2, pet.position.y - BLOB_FEET_Y);
    lv_image_set_scale(pet.image, pet.scale);
    if (!pet.pose_drawn || memcmp(&pet.pose, &pose, sizeof(pose)) != 0) {
        blob_model_render(blob_pixels, pose, face);
        lv_obj_invalidate(pet.image);
        pet.pose_drawn = true;
        pet.pose = pose;
        pet.face = face;
    } else if (memcmp(&pet.face, &face, sizeof(face)) != 0) {
        blob_face_bounds_t bounds;
        blob_face_render(face, &bounds);
        if (bounds.x2 >= 0) {
            // Convert from sprite coordinates around the feet pivot, padding for filtering.
            const lv_area_t update = {
                .x1 = pet.position.x + (bounds.x1 - BLOB_WIDTH / 2) * pet.scale / LV_SCALE_NONE - 2,
                .y1 = pet.position.y + (bounds.y1 - BLOB_FEET_Y) * pet.scale / LV_SCALE_NONE - 2,
                .x2 = pet.position.x + (bounds.x2 - BLOB_WIDTH / 2) * pet.scale / LV_SCALE_NONE + 2,
                .y2 = pet.position.y + (bounds.y2 - BLOB_FEET_Y) * pet.scale / LV_SCALE_NONE + 2,
            };
            lv_obj_invalidate_area(pet.image, &update);
        }
        pet.face = face;
    }

    if (lv_obj_has_flag(pet.bubble, LV_OBJ_FLAG_HIDDEN)) {
        return;
    }
    if (lv_tick_elaps(pet.bubble_start) >= pet.bubble_ms) {
        lv_obj_add_flag(pet.bubble, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(pet.bubble_tail, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    const int height = lv_obj_get_height(pet.bubble);
    const int width = lv_obj_get_width(pet.bubble);
    const int settle = pose.sit * pose.sit * (3 * BLOB_SIT_MAX - 2 * pose.sit);
    const int model_height = 95 - BLOB_SIT_DROP * settle / (BLOB_SIT_MAX * BLOB_SIT_MAX * BLOB_SIT_MAX);
    const int top = pet.position.y - model_height * pet.scale / LV_SCALE_NONE - height - 12;
    lv_obj_set_pos(pet.bubble, LV_CLAMP(18, pet.position.x - width / 2, ENCLOSURE_PIXELS - width - 18), top);
    lv_obj_set_pos(pet.bubble_tail, pet.position.x - 4, top + height - 5);
}

static void set_destination(lv_point_t target, const char *reason, bool dash, bool explore)
{
    pet.origin = pet.position;
    pet.target = enclosure_ground(current_enclosure(), target);
    const int dx = pet.target.x - pet.origin.x;
    const int dy = pet.target.y - pet.origin.y;
    pet.distance = LV_MAX(abs(dx), abs(dy));
    pet.heading = (int)(atan2f(dx, dy) * 57.29578f);
    pet.step_length = LV_MAX(8, (dash ? 19 : 14) * pet.scale / LV_SCALE_NONE);
    pet.travel_ms = dash ? 230 + pet.distance * 6 : 450 + pet.distance * 13;
    pet.phase_start = lv_tick_get();
    pet.dashing = dash;
    pet.exploring = explore;
    pet.resting = false;
    ESP_LOGI(TAG, "roam: %s %d,%d", reason, (int)pet.target.x, (int)pet.target.y);
}

static void draw_prop_shadow(lv_point_t point, int scale, int lift)
{
    lv_image_set_scale(care.prop_shadow, scale + lift);
    const lv_opa_t opacity = LV_MAX(LV_OPA_20, LV_OPA_50 - 2 * lift);
    if (lv_obj_get_style_image_opa(care.prop_shadow, LV_PART_MAIN) != opacity) {
        lv_obj_set_style_image_opa(care.prop_shadow, opacity, 0);
    }
    lv_obj_set_pos(care.prop_shadow, point.x - SHADOW_W / 2, point.y - SHADOW_H / 2);
}

static void draw_ball(care_bounce_t motion)
{
    const int scale = scale_at(play.position.y);
    const int lift = (motion.lift * scale + LV_SCALE_NONE / 2) / LV_SCALE_NONE;
    play.radius = (BALL_FLOOR - BEACH_BALL_SIZE / 2) * scale / LV_SCALE_NONE;
    draw_prop_shadow(play.position, scale * 3 / 5, lift);
    lv_obj_set_pos(play.image, play.position.x - BEACH_BALL_SIZE / 2,
                   play.position.y - BALL_FLOOR - lift);
    lv_image_set_scale_x(play.image, scale * (100 + motion.squash / 2) / 100);
    lv_image_set_scale_y(play.image, scale * (100 - motion.squash) / 100);
    if (play.drawn_spin != play.spin) {
        beach_ball_render(ball_pixels, play.spin);
        lv_obj_invalidate(play.image);
        play.drawn_spin = play.spin;
    }
}

static void roll_ball(lv_point_t target, ball_phase_t phase, uint32_t now)
{
    play.from = play.position;
    play.target = target;
    play.roll_start = now;
    const int dx = target.x - play.from.x;
    const int dy = target.y - play.from.y;
    const int distance = LV_MAX(1, LV_MAX(abs(dx), abs(dy)));
    const uint32_t toss = esp_random();
    const int bend = (int)(toss % 17) - 8;
    play.curve = (lv_point_t){ bend * dy / distance, -bend * dx / distance };
    play.bounce_peak = (phase == BALL_OUTBOUND ? 26 : 21) + (int)((toss >> 8) % 11);
    play.roll_ms = 240 + 3 * distance;
    play.phase = phase;
    if (phase == BALL_OUTBOUND) {
        lv_timer_set_period(motion_timer, PLAY_MOTION_MS);
        lv_timer_ready(motion_timer);
    }
}

static void send_ball(int tap_offset, uint32_t now)
{
    const int side = pet.position.x < play.home.x ? 1 : -1;
    const uint32_t toss = esp_random();
    const int distance = LV_CLAMP(86, 92 + (int)(toss % 9) - 4 - side * tap_offset / 3, 98);
    const int depth = 65 + (int)((toss >> 8) % 15) - 7;
    const lv_point_t target = {play.home.x + side * distance, play.home.y - depth};
    roll_ball(enclosure_ground(current_enclosure(), target), BALL_OUTBOUND, now);
    show_thought("I can catch it!", now);
}

static void advance_ball(uint32_t now)
{
    if (care.action != CARE_PLAY || (play.phase != BALL_OUTBOUND && play.phase != BALL_RETURNING)) {
        return;
    }
    const uint32_t hold = play.phase == BALL_RETURNING ? BALL_CONTACT_MS : 0;
    const uint32_t age = now - play.roll_start;
    if (age < hold) {
        return;
    }
    const uint32_t elapsed = LV_MIN(age - hold, play.roll_ms);
    const int phase = elapsed * PROGRESS_MAX / play.roll_ms;
    const int remaining = PROGRESS_MAX - phase;
    const int progress = PROGRESS_MAX - remaining * remaining / PROGRESS_MAX;
    const int bow = 4 * progress * (PROGRESS_MAX - progress) / PROGRESS_MAX;
    const lv_point_t next = enclosure_ground(current_enclosure(), (lv_point_t){
        play.from.x + ((play.target.x - play.from.x) * progress + play.curve.x * bow) / PROGRESS_MAX,
        play.from.y + ((play.target.y - play.from.y) * progress + play.curve.y * bow) / PROGRESS_MAX,
    });
    const int dx = abs(next.x - play.position.x);
    const int dy = abs(next.y - play.position.y);
    const int travelled = LV_MAX(dx, dy) + LV_MIN(dx, dy) / 2;
    const int direction = play.target.x >= play.from.x ? 1 : -1;
    play.spin = (play.spin + direction * travelled * 57 / LV_MAX(1, play.radius)) % 360;
    play.position = next;
    draw_ball(beach_ball_motion(elapsed, play.roll_ms, play.bounce_peak));
    if (elapsed < play.roll_ms) {
        return;
    }
    if (play.phase == BALL_RETURNING) {
        play.phase = BALL_READY;
        lv_timer_set_period(motion_timer, MOTION_MS);
        ESP_LOGI(TAG, "play: ball ready %d,%d", (int)play.position.x, (int)play.position.y);
        show_thought("Your turn! Tap the ball.", now);
    } else {
        const int offset = play.position.x < play.home.x ? 15 : -15;
        set_destination((lv_point_t){play.position.x + offset, play.position.y + 4},
                        "play", true, false);
        play.phase = BALL_CHASING;
    }
}

static void end_care(void)
{
    if (care.action == CARE_NONE) {
        return;
    }
    if (care.action == CARE_PLAY) {
        lv_timer_set_period(motion_timer, MOTION_MS);
        pet.travel_ms = 0;
        pet.phase_start = lv_tick_get();
        pet.pause_ms = 600;
        lv_label_set_text_static(care.play_label, "Play");
    }
    care.action = CARE_NONE;
    lv_obj_add_flag(care.food, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(play.image, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(care.prop_shadow, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < WASH_BUBBLES; i++) {
        lv_obj_add_flag(care.bubbles[i], LV_OBJ_FLAG_HIDDEN);
    }
}

static void show_care_status(void)
{
    lv_label_set_text_fmt(care.status, "Fullness %d    Happy %d    Clean %d",
                          100 - care.hunger, care.happiness, care.cleanliness);
    lv_label_set_text_static(care.play_label, care.action == CARE_PLAY ? "Stop" : "Play");
}

static void report_care(const char *action)
{
    ESP_LOGI(TAG, "care: %s hunger=%d happiness=%d bond=%d cleanliness=%d energy=%d",
             action, care.hunger, care.happiness, care.bond, care.cleanliness, pet.energy);
}

static void advance_needs(uint32_t now)
{
    const int minutes = (now - care.needs_tick) / NEEDS_MINUTE_MS;
    if (minutes == 0) {
        return;
    }
    care.needs_tick += minutes * NEEDS_MINUTE_MS;
    care.hunger = LV_MIN(100, care.hunger + minutes);
    care.cleanliness = LV_MAX(0, care.cleanliness - minutes);
    if (!lv_obj_has_flag(care.menu, LV_OBJ_FLAG_HIDDEN)) {
        show_care_status();
    }
}

static void settle(uint32_t now, bool tired)
{
    pet.rest_start = now;
    pet.resting = true;
    pet.walks_until_sit = lv_rand(2, 4);
    const char *thought = tired ? "I could use a rest." :
                          care.hunger >= 70 ? "I could use a snack." :
                          care.cleanliness <= 45 ? "A rinse would feel good." :
                          current_enclosure()->rest_thought;
    show_thought(thought, now);
    ESP_LOGI(TAG, "rest: sitting %d,%d", (int)pet.position.x, (int)pet.position.y);
}

static void place_feet(blob_pose_t *pose, int travelled)
{
    if (!pet.distance) {
        return;
    }
    const int length = pet.step_length;
    const int half = length / 2;
    const int fade = LV_MIN(half, LV_MIN(travelled, pet.distance - travelled));
    const int dx = pet.target.x - pet.origin.x;
    const int dy = pet.target.y - pet.origin.y;
    const int scale = scale_at(pet.position.y);

    for (int i = 0; i < 2; i++) {
        const int phase = (travelled + i * length) % (2 * length);
        // The stance offset retreats as the body moves so its ground contact stays put.
        const int swing = (phase - length) * 180 / length;
        const int offset = phase < length ? half - phase :
                           -half * lv_trigo_cos(swing) / LV_TRIGO_SIN_MAX;
        pose->feet[i].x = offset * fade * dx * LV_SCALE_NONE / (half * pet.distance * scale);
        pose->feet[i].y = offset * fade * dy * LV_SCALE_NONE / (half * pet.distance * scale);
        if (phase >= length) {
            const int raised = lv_trigo_sin(swing);
            const int rounded = raised * raised / LV_TRIGO_SIN_MAX;
            pose->feet[i].lift = (pet.dashing ? 8 : 6) * fade * rounded / half / LV_TRIGO_SIN_MAX;
        }
    }
}

static void walk_pose(blob_pose_t *pose, uint32_t now)
{
    uint32_t elapsed = now - pet.phase_start;
    if (pet.travel_ms && pet.sit) {
        pet.phase_start = now;
        return;
    }
    if (pet.travel_ms && elapsed >= pet.travel_ms) {
        pet.position = pet.target;
        pet.energy = LV_MAX(0, pet.energy - pet.distance / 30 - (pet.dashing ? 7 : 1));
        pet.travel_ms = 0;
        pet.phase_start = now;
        pet.pause_ms = lv_rand(600, 1100);
        elapsed = 0;
        ESP_LOGI(TAG, "roam: reached %d,%d", (int)pet.position.x, (int)pet.position.y);
        if (care.action == CARE_PLAY && play.phase == BALL_CHASING) {
            care.happiness = LV_MIN(100, care.happiness + 12);
            care.bond = LV_MIN(100, care.bond + 4);
            care.cleanliness = LV_MAX(0, care.cleanliness - 15);
            roll_ball(play.home, BALL_RETURNING, now);
            report_care("play");
            if (!lv_obj_has_flag(care.menu, LV_OBJ_FLAG_HIDDEN)) {
                show_care_status();
            }
        }
        if (care.action == CARE_FEED) {
            care.started = now;
            pet.pause_ms = CARE_MS + 450;
        }
        if (pet.exploring && --pet.walks_until_sit == 0) {
            settle(now, pet.energy <= 24);
        }
    }
    if (pet.resting) {
        const uint32_t rest_age = now - pet.rest_start;
        if (rest_age >= REST_MS) {
            pet.resting = false;
            pet.energy = LV_MIN(100, pet.energy + 24);
            pet.phase_start = now;
            pet.pause_ms = 800;
            ESP_LOGI(TAG, "rest: energy %d", pet.energy);
        }
        return;
    }
    if (care.action == CARE_NONE && !pet.travel_ms && elapsed >= pet.pause_ms) {
        if (pet.energy <= 24) {
            settle(now, true);
            return;
        }
        const enclosure_t *place = current_enclosure();
        set_destination((lv_point_t){lv_rand(place->far_left, place->far_right),
                                     lv_rand(place->top, place->bottom)}, "exploring", false, true);
        elapsed = 0;
    }
    if (!pet.travel_ms) {
        return;
    }

    const int phase = elapsed * PROGRESS_MAX / pet.travel_ms;
    const int eased = phase * phase / PROGRESS_MAX * (3 * PROGRESS_MAX - 2 * phase) / PROGRESS_MAX;
    pet.position.x = pet.origin.x + (pet.target.x - pet.origin.x) * eased / PROGRESS_MAX;
    pet.position.y = pet.origin.y + (pet.target.y - pet.origin.y) * eased / PROGRESS_MAX;
    pose->yaw = pet.heading;
    if (care.action == CARE_FEED) {
        const int remaining = LV_MIN(pet.travel_ms - elapsed, 220);
        pose->yaw = pet.heading * remaining / 220;
    } else if (care.action == CARE_PLAY && play.phase == BALL_CHASING) {
        const int toward_ball = play.position.x > pet.target.x ? 90 : -90;
        const int turn = (toward_ball - pet.heading + 540) % 360 - 180;
        const int remaining = LV_MIN(pet.travel_ms - elapsed, 220);
        pose->yaw = pet.heading + turn * (220 - remaining) / 220;
    }

    const int travelled = pet.distance * eased / PROGRESS_MAX;
    place_feet(pose, travelled);
    const int cycle = travelled * 180 / pet.step_length;
    const int fade = LV_MIN(6, LV_MIN(travelled, pet.distance - travelled));
    const int fore_aft = lv_trigo_cos(cycle) * fade / 6;
    const int step = lv_trigo_sin(cycle) * fade / 6;
    pose->arm_swing = -5 * fore_aft / LV_TRIGO_SIN_MAX;
    pose->bank = 2 * step / LV_TRIGO_SIN_MAX;
    pose->squash = (pet.dashing ? 3 : 2) * (LV_TRIGO_SIN_MAX - abs(step)) *
                   fade / (6 * LV_TRIGO_SIN_MAX);
}

static bool select_enclosure(unsigned index);

static int care_progress(int age, int duration)
{
    const int t = LV_CLAMP(0, age, duration) * PROGRESS_MAX / duration;
    return t * t / PROGRESS_MAX * (3 * PROGRESS_MAX - 2 * t) / PROGRESS_MAX;
}

static void draw_dew(int scoop, uint32_t now)
{
    const int age = now - care.started;
    const bool approaching = pet.travel_ms != 0;
    if (!approaching && age >= DEW_FINISH_MS) {
        lv_obj_add_flag(care.food, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(care.prop_shadow, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    int scale = scale_at(care.dew.y);
    const care_bounce_t drop = dew_drop_motion(now - care.dew_dropped);
    int squash = drop.squash;
    int x = care.dew.x;
    int y = care.dew.y - (DEW_FLOOR_OFFSET * (100 - squash) + 100 * drop.lift) * scale /
                         (100 * LV_SCALE_NONE);
    int tilt = drop.lift > 2 ? 2 * squash : 0;
    int shadow_lift = drop.lift * scale / LV_SCALE_NONE;
    int shadow = scale * 2 / 5;
    if (scoop) {
        int palm_x, palm_y;
        blob_scoop_center(scoop, &palm_x, &palm_y);
        const int grip = care_progress(age - (DEW_GRASP_MS - 90), 90);
        x += (pet.position.x + palm_x * pet.scale / LV_SCALE_NONE - x) * grip / PROGRESS_MAX;
        y += (pet.position.y + palm_y * pet.scale / LV_SCALE_NONE - y) * grip / PROGRESS_MAX;
        const int sip = care_progress(age - DEW_SIP_MS, DEW_FINISH_MS - DEW_SIP_MS);
        const int lift = LV_MAX(0, scoop - BLOB_SCOOP_STEPS);
        const int jiggle = dew_jiggle(age - DEW_GRASP_MS + 80, -31) + dew_jiggle(age - DEW_SIP_MS, 23);
        squash += jiggle * grip / PROGRESS_MAX;
        y -= 6 * sip / PROGRESS_MAX;
        scale = LV_MAX(1, scale * (PROGRESS_MAX - sip) / PROGRESS_MAX);
        tilt = -17 * lift + 3 * jiggle * grip / PROGRESS_MAX;
        shadow_lift += 2 * lift;
        shadow = shadow * (BLOB_SCOOP_STEPS - lift) / BLOB_SCOOP_STEPS;
    }
    lv_image_set_rotation(care.food, tilt);
    lv_image_set_scale_x(care.food, scale * (100 + squash / 2) / 100);
    lv_image_set_scale_y(care.food, scale * (100 - squash) / 100);
    lv_obj_set_pos(care.food, x - DEW_WIDTH / 2, y - DEW_HEIGHT / 2);
    if (shadow) {
        draw_prop_shadow(care.dew, shadow, shadow_lift);
    }
    lv_obj_set_flag(care.prop_shadow, LV_OBJ_FLAG_HIDDEN, !shadow);
}

static void animate_care(blob_pose_t *pose, uint32_t now)
{
    const uint32_t age = now - care.started;
    if (care.action == CARE_PLAY) {
        const uint32_t nudge = now - play.roll_start;
        if (play.phase == BALL_RETURNING && nudge < BALL_CONTACT_MS + 150) {
            pose->yaw = play.from.x > pet.position.x ? 90 : -90;
            const int stroke = nudge < BALL_CONTACT_MS ? care_progress(nudge, BALL_CONTACT_MS) :
                               PROGRESS_MAX - care_progress(nudge - BALL_CONTACT_MS, 150);
            pose->reach = 6 * stroke / PROGRESS_MAX;
            pose->squash = 3 * stroke / PROGRESS_MAX;
        }
        return;
    }
    if (care.action == CARE_FEED) {
        const bool drinking = pet.travel_ms == 0;
        if (drinking && age >= CARE_MS) {
            care.hunger = LV_MAX(0, care.hunger - 25);
            end_care();
            show_thought("That was refreshing!", now);
            report_care("feed");
            if (!lv_obj_has_flag(care.menu, LV_OBJ_FLAG_HIDDEN)) {
                show_care_status();
            }
            return;
        }
        if (drinking) {
            const int grasp = care_progress((int)age - DEW_REACH_MS, DEW_GRASP_MS - DEW_REACH_MS);
            const int lift = care_progress((int)age - DEW_GRASP_MS, DEW_SIP_MS - DEW_GRASP_MS);
            const int release = care_progress((int)age - DEW_FINISH_MS, CARE_MS - DEW_FINISH_MS);
            pose->scoop = BLOB_SCOOP_STEPS * (grasp + lift) * (PROGRESS_MAX - release) /
                          (PROGRESS_MAX * PROGRESS_MAX);
            pose->squash = (7 * (grasp - lift) + 3 * lift) * (PROGRESS_MAX - release) /
                           (PROGRESS_MAX * PROGRESS_MAX);
        }
        return;
    }
    if (care.action == CARE_CLEAN) {
        if (age >= CARE_MS) {
            end_care();
            return;
        }
        pose->yaw = 0;
        const int ease = LV_MIN(care_progress(age, 210), PROGRESS_MAX - care_progress((int)age - 790, 310));
        const int scrub = lv_trigo_sin(age * 720 / CARE_MS);
        pose->bank = 4 * scrub * ease / (LV_TRIGO_SIN_MAX * PROGRESS_MAX);
        pose->scoop = (15 + 3 * scrub / LV_TRIGO_SIN_MAX) * ease / PROGRESS_MAX;
        for (int i = 0; i < WASH_BUBBLES; i++) {
            const int rise = (int)age - (70 + i * 165);
            if (rise >= 0) {
                lv_obj_set_pos(care.bubbles[i], pet.position.x + (i - 1) * (24 + rise / 48) - 6,
                               pet.position.y - 30 - rise / 15);
                lv_obj_set_style_opa(care.bubbles[i], LV_MIN(240, 3 * LV_MIN(rise, CARE_MS - (int)age)), 0);
                lv_obj_remove_flag(care.bubbles[i], LV_OBJ_FLAG_HIDDEN);
            }
        }
    }
}

static void wave_pose(blob_pose_t *pose, int phase)
{
    const int fade = LV_MIN(24, LV_MIN(phase, 180 - phase));
    pose->wave = fade * (48 - fade) * 12 / (24 * 24);
    pose->wave_sway = 5 * lv_trigo_sin((phase - 24) * 7) * pose->wave / (12 * LV_TRIGO_SIN_MAX);
}

static void animate_emotion(blob_pose_t *pose, blob_expression_t expression, uint32_t now, bool direct_gaze)
{
    if (expression == BLOB_NEUTRAL || expression == BLOB_ALERT || expression == BLOB_SLEEPY) {
        return;
    }
    const bool reacting = active_reaction(now) == expression;
    if ((pet.resting || pet.travel_ms) && !reacting) {
        return;
    }
    uint32_t age = reacting ? now - pet.reaction_start : now - pet.phase_start;
    if (!reacting && (expression == BLOB_SAD || expression == BLOB_DISGUSTED)) {
        if (pet.need_pose != expression) {
            pet.need_pose = expression;
            pet.need_pose_start = now;
        }
        age = now - pet.need_pose_start;
    }
    if (expression == BLOB_EXCITED) {
        age = now - play.roll_start;
        if (play.phase == BALL_READY) {
            age -= BALL_CONTACT_MS + play.roll_ms;
        }
    }
    const int duration = reacting && expression >= BLOB_SAD ?
                         PET_DISTRESS_MS : PET_REACTION_MS;
    const int phase = LV_MIN(age, (uint32_t)duration) * 180 / duration;
    const int ease = lv_trigo_sin(phase);
    switch (expression) {
        case BLOB_SMILING:
        case BLOB_CURIOUS: {
            const int tilt = (expression == BLOB_SMILING ? -3 : 5) * ease / LV_TRIGO_SIN_MAX;
            pose->bank = LV_CLAMP(-5, pose->bank + tilt, 5);
            pose->squash = LV_MAX(pose->squash, (expression == BLOB_SMILING ? 3 : 1) * ease / LV_TRIGO_SIN_MAX);
            break;
        }
        case BLOB_SAD: {
            const int slump = reacting ? ease * PROGRESS_MAX / LV_TRIGO_SIN_MAX :
                              care_progress(LV_MIN(age, 500U), 500);
            pose->squash = 8 * slump / PROGRESS_MAX;
            pose->bank = -4 * slump / PROGRESS_MAX;
            break;
        }
        case BLOB_ANGRY:
            pose->squash = LV_MAX(pose->squash, 8 * ease / LV_TRIGO_SIN_MAX);
            pose->scoop = 8 * ease / LV_TRIGO_SIN_MAX;
            pose->bank = LV_CLAMP(-5, pose->bank + 4 * lv_trigo_sin(phase * 4) / LV_TRIGO_SIN_MAX, 5);
            break;
        case BLOB_DISGUSTED:
            pose->squash = 3 + 5 * ease / LV_TRIGO_SIN_MAX;
            pose->bank = 4 + 3 * ease / LV_TRIGO_SIN_MAX;
            pose->scoop = 6 * ease / LV_TRIGO_SIN_MAX;
            if (!direct_gaze) {
                pose->yaw = -18 * ease / LV_TRIGO_SIN_MAX;
            }
            break;
        case BLOB_ANXIOUS: {
            const int shiver = lv_trigo_sin(phase * 6) * ease / LV_TRIGO_SIN_MAX;
            pose->squash = LV_MAX(pose->squash, 6 * ease / LV_TRIGO_SIN_MAX);
            pose->scoop = 9 * ease / LV_TRIGO_SIN_MAX;
            pose->bank = LV_CLAMP(-5, pose->bank + 3 * shiver / LV_TRIGO_SIN_MAX, 5);
            break;
        }
        case BLOB_EXCITED:
            pose->squash = -4 * abs(lv_trigo_sin(phase * 2)) / LV_TRIGO_SIN_MAX;
            pose->arm_swing = 6 * lv_trigo_sin(phase * 2) / LV_TRIGO_SIN_MAX;
            break;
        default:
            break;
    }
}

static blob_face_t expression_at(blob_expression_t expression, uint32_t now, bool direct_gaze)
{
    blob_face_t face = {.expression = expression};
    const int cycle = now % 7600;
    const int blink_age = cycle - (cycle < 4000 ? 1860 : 5290);
    if (blink_age >= 0 && blink_age < 175) {
        face.blink = LV_MIN(8, LV_MIN(blink_age, 175 - blink_age) * 8 / 60);
    }
    if (care.action == CARE_FEED) {
        const uint32_t sip = now - care.started;
        if (!pet.travel_ms && sip >= DEW_SIP_MS && sip < DEW_FINISH_MS) {
            face.mouth = 3;
            face.blink = LV_MAX(face.blink, 5 * lv_trigo_sin((sip - DEW_SIP_MS) * 180 /
                                                           (DEW_FINISH_MS - DEW_SIP_MS)) / LV_TRIGO_SIN_MAX);
        }
    } else if (expression == BLOB_CURIOUS && !direct_gaze) {
        face.look = 2;
    } else if (expression == BLOB_ANXIOUS && !direct_gaze) {
        face.look = 3 * lv_trigo_sin((now - pet.reaction_start) * 720 / PET_DISTRESS_MS) / LV_TRIGO_SIN_MAX;
    } else if (expression == BLOB_DISGUSTED && !direct_gaze) {
        face.look = -2;
    } else if (expression == BLOB_SLEEPY && pet.resting) {
        const uint32_t age = now - pet.rest_start;
        if (age > 220 && age < 940) {
            face.mouth = 6 * lv_trigo_sin((age - 220) * 180 / 720) / LV_TRIGO_SIN_MAX;
        }
    } else if (expression == BLOB_NEUTRAL && !pet.travel_ms && !direct_gaze) {
        const int glance = now % 2700;
        if (glance < 640) {
            const int offset = LV_MIN(3, LV_MIN(glance, 640 - glance) / 45);
            face.look = (now / 2700) % 2 ? offset : -offset;
        }
    }
    return face;
}

#if AEROCUB_PET_LINK
static bool greet_neighbor(blob_pose_t *pose, uint32_t now, bool human_greeting)
{
    enum { VISIT_THOUGHT_MS = 2200, VISIT_WAVE_MS = 1100 };
    static enum { WAVE_IDLE, WAVE_PENDING, WAVE_ACTIVE } wave;
    static uint32_t wave_at;
    const unsigned events = pet_link_take_events();
    const char *thought = NULL;
    if (events & PET_LINK_LEFT) {
        wave = WAVE_IDLE;
        thought = "See you later!";
        ESP_LOGI(TAG, "neighbor: left");
    }
    if (events & PET_LINK_JOINED) {
        care.happiness = LV_MIN(100, care.happiness + 6);
        thought = "A neighbor came to visit!";
        ESP_LOGI(TAG, "neighbor: joined");
    }
    if (events & PET_LINK_SENT) {
        thought = "I waved to my neighbor!";
        ESP_LOGI(TAG, "neighbor: sent");
    }
    if (events & PET_LINK_RECEIVED) {
        thought = "My neighbor says hi!";
        ESP_LOGI(TAG, "neighbor: greeted");
    }
    if (thought && (pet.bubble_ms != VOICE_THOUGHT_MS || now - pet.bubble_start >= pet.bubble_ms)) {
        set_thought(thought, now, VISIT_THOUGHT_MS);
    }
    if (wave == WAVE_IDLE && (events & (PET_LINK_JOINED | PET_LINK_SENT | PET_LINK_RECEIVED))) {
        wave = WAVE_PENDING;
    }
    if (human_greeting || care.action != CARE_NONE || pet.travel_ms) {
        if (wave == WAVE_ACTIVE) {
            wave = WAVE_IDLE;
        }
        return false;
    }
    if (wave == WAVE_PENDING) {
        wave_at = now;
        wave = WAVE_ACTIVE;
    }
    const uint32_t age = now - wave_at;
    if (wave == WAVE_ACTIVE && age < VISIT_WAVE_MS) {
        wave_pose(pose, age * 180 / VISIT_WAVE_MS);
        return true;
    }
    wave = WAVE_IDLE;
    return false;
}
#endif

static void wander(lv_timer_t *timer)
{
    (void)timer;
    const uint32_t now = lv_tick_get();
    const unsigned buttons = board_io_take_presses();
    if (buttons & BOARD_BOOT_PRESSED) {
        ESP_LOGI(TAG, "button: BOOT");
        select_enclosure((habitat.index + 1) % ENCLOSURE_COUNT);
    }
    if (buttons & BOARD_AI_PRESSED) {
        ESP_LOGI(TAG, "button: AI");
        show_thought("Checking my microphone.", now);
    }
    if (buttons & BOARD_VOICE_LISTENING) {
        pet.voice_active = true;
        set_thought("Listening...", now, VOICE_THOUGHT_MS);
    }
    if (buttons & BOARD_VOICE_THINKING) {
        pet.voice_active = true;
        set_thought("Thinking...", now, VOICE_THOUGHT_MS);
    }
    if (buttons & BOARD_VOICE_ERROR) {
        pet.voice_active = false;
        react(BLOB_ANXIOUS, now);
        set_thought("I couldn't record that.", now, VOICE_THOUGHT_MS);
    }
    if (console_ready) {
        char samples[16];
        const int count = read(STDIN_FILENO, samples, sizeof(samples));
        for (int i = 0; i < count; i++) {
            const char intent = board_voice_input(samples[i]);
            if (intent) {
                answer_voice(intent, now);
            }
#if CONFIG_AEROCUB_SIMULATOR
#if AEROCUB_PET_LINK
            pet_link_mock_input(samples[i]);
#endif
            if (samples[i] == '+' || samples[i] == '-') {
                aerocub_report_direct_gaze(samples[i] == '+');
            } else if (samples[i] == '?') {
                ESP_LOGI(TAG, "budget: lvgl_stack=%u internal=%zu psram=%zu dma_block=%zu",
                         (unsigned)uxTaskGetStackHighWaterMark(NULL),
                         heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                         heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT),
                         heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA));
            }
#endif
        }
    }
    if (board_voice_timed_out()) {
        answer_voice('O', now);
    }
#if AEROCUB_LOCAL_VOICE
    const char local_intent = board_voice_take_local_reply();
    if (local_intent) {
        answer_voice(local_intent, now);
    }
#endif
    advance_needs(now);
    if (pet.need_pose != BLOB_NEUTRAL && pet.need_pose != unmet_need()) {
        pet.need_pose = BLOB_NEUTRAL;
    }
    bool wave_started, direct_gaze;
    const int wave = attention_wave(now, &wave_started, &direct_gaze);
    blob_pose_t pose = {0};
    if (wave_started) {
        end_care();
        pet.travel_ms = 0;
        pet.resting = false;
        show_thought("Hi, I see you!", now);
    }
    bool neighbor_wave = false;
#if AEROCUB_PET_LINK
    neighbor_wave = greet_neighbor(&pose, now, wave >= 0 || direct_gaze);
#endif
    if (wave >= 0) {
        if (abs(pet.pose.yaw) <= 12 && pet.sit <= 2) {
            wave_pose(&pose, wave);
        }
        if (pose.wave && !pet.waving) {
            pet.waving = true;
            ESP_LOGI(TAG, "attention: wave");
        }
        pet.phase_start = now;
        pet.pause_ms = 950;
    } else {
        if (pet.waving) {
            pet.waving = false;
            ESP_LOGI(TAG, "attention: wave ended");
        }
        if (!neighbor_wave || pet.resting) {
            walk_pose(&pose, now);
        }
        advance_ball(now);
    }
    if (direct_gaze) {
        pose.yaw = 0;
    }
    animate_care(&pose, now);

    const bool greeting = wave >= 0 || neighbor_wave;
    const bool listening = pet.voice_active && now - pet.bubble_start < VOICE_THOUGHT_MS;
    const bool listening_face = listening && (care.action == CARE_NONE || care.action == CARE_PLAY);
    const blob_expression_t expression = greeting ? BLOB_SMILING :
                                         listening_face ? BLOB_ALERT : mood_at(now);
    const int desired_sit = pet.resting ? BLOB_SIT_MAX : 0;
    pet.sit += LV_CLAMP(-1, desired_sit - pet.sit, 1);
    pose.sit = pet.sit;
    if (pet.resting) {
        const uint32_t age = now - pet.rest_start;
        if (age < 420) {
            pose.bank = 3 * lv_trigo_sin(age * 180 / 420) / LV_TRIGO_SIN_MAX;
        } else if (age >= 1300 && age < 2400) {
            pose.squash = 2 * lv_trigo_sin((age - 1300) * 180 / 1100) / LV_TRIGO_SIN_MAX;
        }
    }
    if (!greeting && !listening && (expression == BLOB_EXCITED || care.action == CARE_NONE)) {
        animate_emotion(&pose, expression, now, direct_gaze);
    }
    const int turn = (pose.yaw - pet.pose.yaw + 540) % 360 - 180;
    const int turn_step = LV_CLAMP(4, (abs(turn) + 2) / 3, 16);
    pose.yaw = (pet.pose.yaw + LV_CLAMP(-turn_step, turn, turn_step) + 540) % 360 - 180;
    draw_pet(pose, expression_at(expression, now, direct_gaze));
    if (care.action == CARE_FEED) {
        draw_dew(pose.scoop, now);
    }
}

static void pet_tapped(void)
{
#if AEROCUB_PET_LINK
    pet_link_greet();
#endif
    const uint32_t now = lv_tick_get();
    pet.pet_touches = now - pet.pet_touch_at < PET_TAP_CHAIN_MS ? LV_MIN(3, pet.pet_touches + 1) : 1;
    pet.pet_touch_at = now;
    if (pet.pet_touches == 3) {
        react(BLOB_ANGRY, now);
        show_thought("Easy. I need a moment.", now);
        ESP_LOGI(TAG, "touch: angry");
        return;
    }
    pet.happy = !pet.happy;
    react(pet.happy ? BLOB_SMILING : BLOB_CURIOUS, now);
    const char *thought = pet.energy <= 24 ? "I could use a rest." :
                          pet.happy ? "That made me happy!" : "I wonder what is over there.";
    show_thought(thought, now);
    ESP_LOGI(TAG, "touch: %s", pet.happy ? "happy" : "curious");
}

static void habitat_tapped(lv_event_t *event)
{
    (void)event;
    lv_indev_t *input = lv_indev_active();
    if (!input) {
        return;
    }
    lv_point_t point;
    lv_indev_get_point(input, &point);
    if (care.action == CARE_PLAY) {
        const int dx = point.x - play.position.x;
        const int dy = point.y - (play.position.y - play.radius);
        const int hit = play.radius + 6;
        if (play.phase == BALL_READY && dx * dx + dy * dy <= hit * hit) {
            const uint32_t now = lv_tick_get();
            if (pet.energy <= 12) {
                end_care();
                react(BLOB_ANXIOUS, now);
                show_thought("I could use a rest.", now);
                return;
            }
            ESP_LOGI(TAG, "play: tap %d,%d", (int)point.x, (int)point.y);
            send_ball(dx, now);
        }
        return;
    }
    if (care.action != CARE_NONE) {
        return;
    }
    const int x = (point.x - pet.position.x) * LV_SCALE_NONE / pet.scale + BLOB_WIDTH / 2;
    const int y = (point.y - pet.position.y) * LV_SCALE_NONE / pet.scale + BLOB_FEET_Y;
    if (x >= 0 && x < BLOB_WIDTH && y >= 0 && y < BLOB_HEIGHT &&
        (blob_pixels[y * BLOB_WIDTH + x] >> 24) != 0) {
        pet.tapped = false;
        pet_tapped();
        return;
    }
    const lv_point_t floor = enclosure_ground(current_enclosure(), point);
    if (floor.x != point.x || floor.y != point.y) {
        pet.tapped = false;
        return;
    }
    const uint32_t now = lv_tick_get();
    const bool dash = pet.tapped && now - pet.tap_at < 380 && pet.energy > 12 &&
                      abs(point.x - pet.last_tap.x) < 23 && abs(point.y - pet.last_tap.y) < 23;
    pet.last_tap = point;
    pet.tap_at = now;
    pet.tapped = !dash;
    set_destination(point, dash ? "dash" : "guided", dash, false);
}

static bool select_enclosure(unsigned index)
{
    const lv_image_dsc_t *image = enclosure_image(index);
    if (!image) {
        show_thought("I couldn't open that enclosure.", lv_tick_get());
        return false;
    }
    habitat.index = index;
    lv_image_set_src(habitat.scene, image);
    const enclosure_t *place = current_enclosure();
    lv_obj_set_style_image_recolor(pet.shadow, lv_color_hex(place->ground_shadow), 0);
    lv_obj_set_style_image_recolor(care.prop_shadow, lv_color_hex(place->ground_shadow), 0);
    for (unsigned i = 0; i < ENCLOSURE_COUNT; i++) {
        lv_obj_set_state(habitat.tabs[i], LV_STATE_CHECKED, i == index);
        lv_obj_set_style_text_color(lv_obj_get_child(habitat.tabs[i], 0),
                                    lv_color_hex(i == index ? 0xF1FFFF : 0x153B45), 0);
    }
    end_care();
    pet.position = place->spawn;
    pet.phase_start = lv_tick_get();
    pet.pause_ms = 1900;
    pet.travel_ms = 0;
    pet.sit = 0;
    pet.walks_until_sit = 1;
    pet.resting = false;
    pet.reaction = BLOB_NEUTRAL;
    pet.pet_touches = 0;
    pet.tapped = false;
    lv_obj_add_flag(care.menu, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(appearance.palette, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(pet.bubble, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(pet.bubble_tail, LV_OBJ_FLAG_HIDDEN);
    draw_pet((blob_pose_t){0}, (blob_face_t){0});
    ESP_LOGI(TAG, "enclosure: %s", place->name);
    return true;
}

static void tab_tapped(lv_event_t *event)
{
    const unsigned index = (unsigned)(uintptr_t)lv_event_get_user_data(event);
    if (index != habitat.index) {
        select_enclosure(index);
    }
}

static lv_obj_t *make_ground_shadow(lv_obj_t *screen)
{
    for (int y = 0; y < SHADOW_H; y++) {
        for (int x = 0; x < SHADOW_W; x++) {
            const int dx = 2 * x + 1 - SHADOW_W;
            const int dy = 2 * y + 1 - SHADOW_H;
            const int strength = LV_MAX(0, 1023 - dx * dx * 1024 / (SHADOW_W * SHADOW_W) -
                                         dy * dy * 1024 / (SHADOW_H * SHADOW_H));
            shadow_pixels[y * SHADOW_W + x] = strength * strength / 4096;
        }
    }
    lv_obj_t *shadow = lv_image_create(screen);
    lv_image_set_src(shadow, &shadow_image);
    lv_image_set_pivot(shadow, SHADOW_W / 2, SHADOW_H / 2);
    lv_obj_set_style_image_recolor_opa(shadow, LV_OPA_COVER, 0);
    lv_obj_set_style_image_opa(shadow, LV_OPA_70, 0);
    lv_obj_remove_flag(shadow, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return shadow;
}

static lv_obj_t *label(lv_obj_t *parent, const char *text, uint32_t color)
{
    lv_obj_t *obj = lv_label_create(parent);
    lv_label_set_text_static(obj, text);
    lv_obj_set_style_text_font(obj, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
    return obj;
}

static void shape(lv_obj_t *obj, uint32_t color, lv_opa_t opacity, int radius)
{
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, opacity, 0);
    lv_obj_set_style_radius(obj, radius, 0);
}

static void aqua_glass(lv_obj_t *obj, lv_color_t pearl, lv_color_t tint, int radius)
{
    shape(obj, 0, LV_OPA_COVER, radius);
    lv_obj_set_style_bg_color(obj, pearl, 0);
    lv_obj_set_style_bg_grad_color(obj, tint, 0);
    lv_obj_set_style_bg_grad_dir(obj, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_main_stop(obj, 52, 0);
    lv_obj_set_style_bg_grad_stop(obj, 230, 0);
    lv_obj_set_style_border_color(obj, lv_color_hex(0xEEFFFF), 0);
    lv_obj_set_style_border_opa(obj, LV_OPA_80, 0);
    lv_obj_set_style_border_width(obj, 1, 0);
}

static void make_bubble(lv_obj_t *screen)
{
    pet.bubble_tail = lv_obj_create(screen);
    shape(pet.bubble_tail, 0xC9F3EC, LV_OPA_COVER, 2);
    lv_obj_set_size(pet.bubble_tail, 10, 10);
    lv_obj_set_style_transform_rotation(pet.bubble_tail, 450, 0);
    lv_obj_set_style_transform_pivot_x(pet.bubble_tail, 5, 0);
    lv_obj_set_style_transform_pivot_y(pet.bubble_tail, 5, 0);

    pet.bubble = label(screen, "", 0x163E4C);
    lv_obj_set_style_bg_color(pet.bubble, lv_color_hex(0xFAFFFF), 0);
    lv_obj_set_style_bg_grad_color(pet.bubble, lv_color_hex(0xC9F3EC), 0);
    lv_obj_set_style_bg_grad_dir(pet.bubble, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(pet.bubble, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(pet.bubble, 16, 0);
    lv_obj_set_style_pad_hor(pet.bubble, 15, 0);
    lv_obj_set_style_pad_ver(pet.bubble, 9, 0);
    lv_obj_set_style_shadow_width(pet.bubble, 12, 0);
    lv_obj_set_style_shadow_offset_y(pet.bubble, 4, 0);
    lv_obj_set_style_shadow_color(pet.bubble, lv_color_hex(0x163E4C), 0);
    lv_obj_set_style_shadow_opa(pet.bubble, LV_OPA_20, 0);
    lv_obj_add_flag(pet.bubble, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(pet.bubble_tail, LV_OBJ_FLAG_HIDDEN);
}

static void make_controls(lv_obj_t *screen)
{
    lv_display_t *display = lv_obj_get_display(screen);
    const int width = lv_display_get_horizontal_resolution(display) * 76 / 100;
    const int height = lv_display_get_vertical_resolution(display);
    const int inset = height / 10;
    const int available = width - 16;
    const lv_font_t *font = width >= 330 ? &lv_font_montserrat_18 : &lv_font_montserrat_14;
    lv_obj_t *tray = lv_obj_create(screen);
    aqua_glass(tray, lv_color_hex(0x6AB6C3), lv_color_hex(0x226377), 25);
    lv_obj_set_size(tray, width, 50);
    lv_obj_align(tray, LV_ALIGN_BOTTOM_MID, 0, -inset);
    lv_obj_set_style_pad_all(tray, 4, 0);
    lv_obj_set_flex_flow(tray, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(tray, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    for (unsigned i = 0; i < ENCLOSURE_COUNT; i++) {
        lv_obj_t *tab = lv_button_create(tray);
        aqua_glass(tab, lv_color_hex(0xF2FFFF), lv_color_hex(0x98DBE6), LV_RADIUS_CIRCLE);
        lv_obj_set_size(tab, available * (i + 1 == ENCLOSURE_COUNT ? 40 : 30) / 100, 42);
        lv_obj_add_flag(tab, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(tab, lv_color_hex(0x217A92), LV_STATE_CHECKED);
        lv_obj_set_style_bg_grad_color(tab, lv_color_hex(0x084D64), LV_STATE_CHECKED);
        lv_obj_set_style_border_width(tab, 2, LV_STATE_PRESSED);
        lv_obj_t *caption = label(tab, enclosures[i].name, 0x153B45);
        lv_obj_set_style_text_font(caption, font, 0);
        lv_obj_center(caption);
        lv_obj_add_event_cb(tab, tab_tapped, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        habitat.tabs[i] = tab;
    }
}

static void toggle_colors(lv_event_t *event)
{
    (void)event;
    const bool hidden = lv_obj_has_flag(appearance.palette, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(care.menu, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_flag(appearance.palette, LV_OBJ_FLAG_HIDDEN, !hidden);
}

static void pick_color(lv_event_t *event)
{
    appearance.color = (blob_color_t)(uintptr_t)lv_event_get_user_data(event);
    lv_obj_remove_state(appearance.selected, LV_STATE_CHECKED);
    appearance.selected = lv_event_get_target_obj(event);
    lv_obj_add_state(appearance.selected, LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(appearance.swatch, lv_color_hex(pet_colors[appearance.color].swatch), 0);
    lv_obj_add_flag(appearance.palette, LV_OBJ_FLAG_HIDDEN);
    draw_pet(pet.pose, pet.face);
    ESP_LOGI(TAG, "color: %s", pet_colors[appearance.color].name);
}

static void make_color_picker(lv_obj_t *screen)
{
    lv_obj_t *button = lv_button_create(screen);
    aqua_glass(button, lv_color_hex(0xF2FFFF), lv_color_hex(0x98DBE6), LV_RADIUS_CIRCLE);
    lv_obj_set_size(button, 102, 46);
    lv_obj_align(button, LV_ALIGN_TOP_RIGHT, -40, 36);
    lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(button, toggle_colors, LV_EVENT_CLICKED, NULL);
    appearance.swatch = lv_obj_create(button);
    shape(appearance.swatch, pet_colors[BLOB_AQUA].swatch, LV_OPA_COVER, LV_RADIUS_CIRCLE);
    lv_obj_set_style_border_color(appearance.swatch, lv_color_hex(0x377989), 0);
    lv_obj_set_style_border_width(appearance.swatch, 1, 0);
    lv_obj_set_size(appearance.swatch, 16, 16);
    lv_obj_align(appearance.swatch, LV_ALIGN_LEFT_MID, 13, 0);
    lv_obj_align(label(button, "Color", 0x153B45), LV_ALIGN_RIGHT_MID, -12, 0);

    lv_obj_t *palette = lv_obj_create(screen);
    appearance.palette = palette;
    aqua_glass(palette, lv_color_hex(0x6AB6C3), lv_color_hex(0x226377), 22);
    lv_obj_set_size(palette, lv_pct(76), 62);
    lv_obj_align(palette, LV_ALIGN_TOP_MID, 0, 90);
    lv_obj_set_style_pad_all(palette, 6, 0);
    lv_obj_set_flex_flow(palette, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(palette, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_add_flag(palette, LV_OBJ_FLAG_HIDDEN);

    for (unsigned i = 0; i < BLOB_COLOR_COUNT; i++) {
        lv_obj_t *swatch = lv_button_create(palette);
        const lv_color_t tint = lv_color_hex(pet_colors[i].swatch);
        aqua_glass(swatch, lv_color_mix(tint, lv_color_white(), LV_OPA_50), tint, 16);
        lv_obj_set_size(swatch, lv_pct(23), 46);
        lv_obj_add_flag(swatch, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_border_width(swatch, 3, LV_STATE_CHECKED);
        lv_obj_set_style_border_color(swatch, lv_color_hex(0x12434D), LV_STATE_CHECKED);
        lv_obj_set_style_border_opa(swatch, LV_OPA_COVER, LV_STATE_CHECKED);
        lv_obj_center(label(swatch, pet_colors[i].name, 0x163E4C));
        lv_obj_add_event_cb(swatch, pick_color, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        if (i == BLOB_AQUA) {
            appearance.selected = swatch;
            lv_obj_add_state(swatch, LV_STATE_CHECKED);
        }
    }
}

static void toggle_care(lv_event_t *event)
{
    (void)event;
    const bool hidden = lv_obj_has_flag(care.menu, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(appearance.palette, LV_OBJ_FLAG_HIDDEN);
    if (hidden) {
        show_care_status();
    }
    lv_obj_set_flag(care.menu, LV_OBJ_FLAG_HIDDEN, !hidden);
}

static void choose_care(lv_event_t *event)
{
    const care_action_t action = (uintptr_t)lv_event_get_user_data(event);
    const uint32_t now = lv_tick_get();
    if (care.action == CARE_PLAY) {
        end_care();
        care.started = 0;
        if (action == CARE_PLAY) {
            react(BLOB_SAD, now);
            show_thought("Aw, I was having fun.", now);
            lv_obj_add_flag(care.menu, LV_OBJ_FLAG_HIDDEN);
            return;
        }
    }
    if (care.action != CARE_NONE || (care.started && now - care.started < CARE_MS)) {
        return;
    }
    lv_obj_add_flag(care.menu, LV_OBJ_FLAG_HIDDEN);
    if (action == CARE_PLAY && pet.energy <= 12) {
        react(BLOB_ANXIOUS, now);
        show_thought("I could use a rest.", now);
        return;
    }
    care.action = action;
    care.started = now;
    pet.reaction = BLOB_NEUTRAL;
    pet.tapped = false;
    if (action == CARE_PLAY) {
        const enclosure_t *place = current_enclosure();
        play.home = enclosure_ground(place, (lv_point_t){place->spawn.x, place->spawn.y + 34});
        play.position = play.home;
        play.spin = 0;
        pet.travel_ms = 0;
        pet.resting = false;
        draw_ball((care_bounce_t){0});
        lv_obj_remove_flag(play.image, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(care.prop_shadow, LV_OBJ_FLAG_HIDDEN);
        send_ball(0, now);
        return;
    }

    pet.travel_ms = 0;
    pet.resting = false;
    pet.phase_start = now;
    pet.pause_ms = CARE_MS + 450;
    if (action == CARE_FEED) {
        const int side = pet.position.x < ENCLOSURE_PIXELS / 2 ? 1 : -1;
        const lv_point_t drop = {pet.position.x + side * 64, pet.position.y + 12};
        care.dew = enclosure_ground(current_enclosure(), drop);
        care.dew_dropped = now;
        set_destination((lv_point_t){care.dew.x, care.dew.y - 3}, "feed", false, false);
        draw_dew(0, now);
        lv_obj_remove_flag(care.food, LV_OBJ_FLAG_HIDDEN);
        show_thought("A golden drop!", now);
    } else {
        care.cleanliness = 100;
        show_thought("Fresh and clean!", now);
        report_care("clean");
    }
}

static lv_obj_t *care_prop(lv_obj_t *screen, uint32_t pearl, uint32_t tint, int size)
{
    lv_obj_t *prop = lv_obj_create(screen);
    aqua_glass(prop, lv_color_hex(pearl), lv_color_hex(tint), LV_RADIUS_CIRCLE);
    lv_obj_set_size(prop, size, size);
    lv_obj_add_flag(prop, LV_OBJ_FLAG_HIDDEN);
    return prop;
}

static lv_obj_t *care_button(lv_obj_t *parent, const char *text, int width)
{
    lv_obj_t *button = lv_button_create(parent);
    aqua_glass(button, lv_color_hex(0xF2FFFF), lv_color_hex(0x98DBE6), LV_RADIUS_CIRCLE);
    lv_obj_set_size(button, width, 46);
    lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(label(button, text, 0x153B45));
    return button;
}

static lv_obj_t *care_image(lv_obj_t *screen, const lv_image_dsc_t *sprite)
{
    lv_obj_t *image = lv_image_create(screen);
    lv_image_set_src(image, sprite);
    lv_image_set_pivot(image, sprite->header.w / 2, sprite->header.h);
    lv_obj_remove_flag(image, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(image, LV_OBJ_FLAG_HIDDEN);
    return image;
}

static void make_care_menu(lv_obj_t *screen)
{
    care.prop_shadow = make_ground_shadow(screen);
    lv_obj_set_style_image_opa(care.prop_shadow, LV_OPA_50, 0);
    lv_obj_add_flag(care.prop_shadow, LV_OBJ_FLAG_HIDDEN);
    dew_render(dew_pixels);
    care.food = care_image(screen, &dew_image);
    lv_image_set_pivot(care.food, DEW_WIDTH / 2, DEW_HEIGHT / 2);
    play.image = care_image(screen, &ball_image);
    lv_image_set_pivot(play.image, BEACH_BALL_SIZE / 2, BALL_FLOOR);
    for (int i = 0; i < WASH_BUBBLES; i++) {
        care.bubbles[i] = care_prop(screen, 0xF0FFFF, 0x76CFE3, 10 + 3 * i);
    }

    lv_obj_t *button = care_button(screen, "Care", 102);
    lv_obj_align(button, LV_ALIGN_TOP_LEFT, 40, 36);
    lv_obj_add_event_cb(button, toggle_care, LV_EVENT_CLICKED, NULL);

    care.menu = lv_obj_create(screen);
    aqua_glass(care.menu, lv_color_hex(0x6AB6C3), lv_color_hex(0x226377), 22);
    lv_obj_set_size(care.menu, lv_pct(76), 94);
    lv_obj_align(care.menu, LV_ALIGN_TOP_MID, 0, 90);
    lv_obj_set_style_pad_all(care.menu, 6, 0);
    lv_obj_add_flag(care.menu, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *row = lv_obj_create(care.menu);
    shape(row, 0, LV_OPA_TRANSP, 0);
    lv_obj_set_size(row, lv_pct(100), 48);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    const char *actions[] = {"Feed", "Play", "Clean"};
    for (unsigned i = 0; i < sizeof(actions) / sizeof(actions[0]); i++) {
        lv_obj_t *action = care_button(row, actions[i], lv_pct(31));
        lv_obj_add_event_cb(action, choose_care, LV_EVENT_CLICKED, (void *)(uintptr_t)(CARE_FEED + i));
        if (CARE_FEED + i == CARE_PLAY) {
            care.play_label = lv_obj_get_child(action, 0);
        }
    }
    care.status = label(care.menu, "", 0xF1FFFF);
    lv_obj_set_style_text_font(care.status, &lv_font_montserrat_14, 0);
    lv_obj_align(care.status, LV_ALIGN_BOTTOM_MID, 0, -7);
    care.needs_tick = lv_tick_get();
}

void app_main(void)
{
    bsp_display_config_t config = BSP_DISPLAY_DEFAULT_CONFIG();
    // shortcut: use partial flushes until the BSP can send a full frame within the SPI limit.
    config.tear_avoid_mode = ESP_LV_ADAPTER_TEAR_AVOID_MODE_NONE;
    config.buffer_height = 8;
    lv_display_t *display = bsp_display_start_with_config(&config);
    if (!display || !bsp_display_lock(1000)) {
        ESP_LOGE(TAG, "Display startup failed");
        return;
    }

#if CONFIG_AEROCUB_SIMULATOR
    const esp_lv_adapter_draw_bitmap_callbacks_t callbacks = {
        .custom_draw_bitmap = simulator_draw,
    };
    ESP_ERROR_CHECK(esp_lv_adapter_set_draw_bitmap_callbacks(display, &callbacks, NULL));
    lv_display_add_event_cb(display, simulator_refresh_done, LV_EVENT_REFR_READY, NULL);
#endif
    console_ready = fcntl(STDIN_FILENO, F_SETFL, O_NONBLOCK) == 0;
    if (!console_ready) {
        ESP_LOGE(TAG, "Voice console unavailable");
    }

    lv_obj_t *screen = lv_display_get_screen_active(display);
    lv_timer_set_period(lv_display_get_refr_timer(display), DISPLAY_REFRESH_MS);
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
    habitat.scene = lv_image_create(screen);
    lv_indev_t *touch = bsp_display_get_input_dev();
    if (touch) {
        lv_timer_set_period(lv_indev_get_read_timer(touch), TOUCH_POLL_MS);
        lv_obj_add_flag(habitat.scene, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(habitat.scene, habitat_tapped, LV_EVENT_CLICKED, NULL);
    }

    pet.shadow = make_ground_shadow(screen);
    pet.image = lv_image_create(screen);
    lv_obj_remove_flag(pet.image, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    make_controls(screen);
    make_bubble(screen);
    make_color_picker(screen);
    make_care_menu(screen);
    if (select_enclosure(0)) {
        motion_timer = lv_timer_create(wander, MOTION_MS, NULL);
        ESP_LOGI(TAG, "%s", touch ? "ready: enclosure touch enabled" : "ready: display only");
    }
    bsp_display_unlock();
    board_io_start();
#if AEROCUB_PET_LINK
    pet_link_start();
#endif
#if CONFIG_AEROCUB_SIMULATOR
    ESP_LOGI(TAG, "budget: main_stack=%u", (unsigned)uxTaskGetStackHighWaterMark(NULL));
#endif
}
