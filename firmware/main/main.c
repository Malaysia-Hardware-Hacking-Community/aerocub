#include <stdbool.h>
#include <stdatomic.h>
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
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "pet_profile.h"
#include "render_math.h"
#if AEROCUB_CAMERA
#include "pet_camera.h"
#endif
#if !CONFIG_AEROCUB_SIMULATOR && CONFIG_BSP_CO5300_ENABLE_TE
#include "driver/gpio.h"
#include "freertos/semphr.h"
#endif
#include "sprite_format.h"
#if AEROCUB_PET_LINK
#include "pet_link.h"
#endif
#include "pet_sfx.h"

#if CONFIG_AEROCUB_SIMULATOR
#include "esp_heap_caps.h"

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

#if !CONFIG_AEROCUB_SIMULATOR && CONFIG_BSP_CO5300_ENABLE_TE
static SemaphoreHandle_t panel_edge;
static bool first_strip;

static void IRAM_ATTR panel_te_isr(void *context)
{
    BaseType_t wake = pdFALSE;
    xSemaphoreGiveFromISR(panel_edge, &wake);
    if (wake) portYIELD_FROM_ISR();
}

static void sync_first_strip(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_RENDER_START) {
        first_strip = true;
    } else if (first_strip) {
        first_strip = false;
        xSemaphoreTake(panel_edge, 0);
        // A disconnected TE line must never stall touch or voice.
        xSemaphoreTake(panel_edge, pdMS_TO_TICKS(25));
    }
}

static void enable_panel_sync(lv_display_t *display)
{
    const gpio_config_t pin = {
        .pin_bit_mask = 1ULL << BSP_LCD_TE, .mode = GPIO_MODE_INPUT, .intr_type = GPIO_INTR_POSEDGE,
    };
    panel_edge = xSemaphoreCreateBinary();
    esp_err_t err = gpio_install_isr_service(0);
    if (panel_edge && (err == ESP_OK || err == ESP_ERR_INVALID_STATE) &&
        gpio_config(&pin) == ESP_OK && gpio_isr_handler_add(BSP_LCD_TE, panel_te_isr, NULL) == ESP_OK) {
        lv_display_add_event_cb(display, sync_first_strip, LV_EVENT_RENDER_START, NULL);
        lv_display_add_event_cb(display, sync_first_strip, LV_EVENT_FLUSH_START, NULL);
    } else {
        ESP_LOGW("aerocub", "Panel frame synchronization unavailable");
    }
}
#endif

// The BSP rounds columns only; CO5300 also needs an even start row and row count, or odd-row strips land one line off.
static void round_rows(lv_event_t *event)
{
    lv_area_t *area = lv_event_get_param(event);
    area->y1 &= ~1;
    area->y2 |= 1;
}

static const char *TAG = "aerocub";
static int console_input = -1;
static lv_timer_t *motion_timer, *refresh_timer;
static uint32_t motion_period;

enum {
    SHADOW_W = 68,
    SHADOW_H = 14,
    PROGRESS_MAX = 1024,
    PET_REACTION_MS = 520,
    PET_DISTRESS_MS = 1100,
    PET_TAP_CHAIN_MS = 500,
    SAD_HUNGER = 65,
    LOW_CLEANLINESS = 45,
    LOW_HAPPINESS = 30,
    REST_MS = 3500,
    CARE_MS = 1100,
    BALL_CONTACT_MS = 100,
    BALL_FLOOR = BEACH_BALL_SIZE - 1,
    MOTION_MS = 33,
    ACTIVE_MOTION_MS = 14,
    TURN_REFERENCE_MS = 25,
    DEW_REACH_MS = 150,
    DEW_GRASP_MS = 380,
    DEW_SIP_MS = 640,
    DEW_FINISH_MS = 900,
    NEEDS_MINUTE_MS = 60000,
    WASH_BUBBLES = 3,
    DISPLAY_REFRESH_MS = 12,
    TOUCH_POLL_MS = 8,
    SPLASH_MS = 3200,
    SPLASH_FRAME_MS = 45,
    SPLASH_ORB = 124,
    SPLASH_LARGE = 40,
    SPLASH_MEDIUM = 32,
    SPLASH_SMALL = 24,
    THOUGHT_MS = 2800,
    VOICE_THOUGHT_MS = 5500,
    EDITOR_PALETTE_SIZE = BLOB_COLOR_COUNT + 1,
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

static _Alignas(LV_DRAW_BUF_ALIGN) uint16_t blob_pixels[SPRITE_WORDS(BLOB_WIDTH * BLOB_HEIGHT)];
_Static_assert(SPLASH_ORB * SPLASH_ORB + SPLASH_LARGE * SPLASH_LARGE +
               2 * SPLASH_MEDIUM * SPLASH_MEDIUM + SPLASH_SMALL * SPLASH_SMALL <= BLOB_WIDTH * BLOB_HEIGHT,
               "Splash reuses the pet raster");
static _Alignas(LV_DRAW_BUF_ALIGN) uint16_t ball_pixels[SPRITE_WORDS(BEACH_BALL_SIZE * BEACH_BALL_SIZE)];
static _Alignas(LV_DRAW_BUF_ALIGN) uint16_t dew_pixels[SPRITE_WORDS(DEW_WIDTH * DEW_HEIGHT)];
static _Alignas(LV_DRAW_BUF_ALIGN) uint8_t shadow_pixels[SHADOW_W * SHADOW_H];

static const lv_image_dsc_t blob_image = {
    .header = {
        .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565A8,
        .w = BLOB_WIDTH, .h = BLOB_HEIGHT, .stride = BLOB_WIDTH * 2,
    },
    .data_size = sizeof(blob_pixels),
    .data = (const uint8_t *)blob_pixels,
};

static const lv_image_dsc_t compact_blob_image = {
    .header = {
        .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565A8,
        .w = BLOB_COMPACT_WIDTH, .h = BLOB_HEIGHT, .stride = BLOB_COMPACT_WIDTH * 2,
    },
    .data_size = BLOB_COMPACT_WIDTH * BLOB_HEIGHT * 3,
    .data = (const uint8_t *)blob_pixels,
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
        .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565A8,
        .w = BEACH_BALL_SIZE, .h = BEACH_BALL_SIZE, .stride = BEACH_BALL_SIZE * 2,
    },
    .data_size = sizeof(ball_pixels), .data = (const uint8_t *)ball_pixels,
};

static const lv_image_dsc_t dew_image = {
    .header = {
        .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565A8,
        .w = DEW_WIDTH, .h = DEW_HEIGHT, .stride = DEW_WIDTH * 2,
    },
    .data_size = sizeof(dew_pixels), .data = (const uint8_t *)dew_pixels,
};

static struct {
    lv_obj_t *scene;
    unsigned index;
} habitat;

typedef enum { SETUP_SPLASH, SETUP_KIND, SETUP_APPEARANCE, SETUP_NAME, SETUP_HOME, SETUP_DONE } setup_page_t;
enum { SAVE_IDLE, SAVE_WRITING, SAVE_OK, SAVE_FAILED };
enum { SPLASH_HERO = 4 };
static const struct {
    int pond_x, pond_y, sky_x, sky_y, size, start, duration;
} splash_bubbles[] = {
    {29, 358, 91, 112, SPLASH_MEDIUM, 250, 2580},
    {105, 351, 363, 104, SPLASH_LARGE, 570, 2520},
    {47, 384, 63, 214, SPLASH_MEDIUM, 870, 2190},
    {127, 384, 398, 208, SPLASH_SMALL, 730, 2390},
    [SPLASH_HERO] = {75, 300, 178, 127, SPLASH_ORB, 300, 2080},
};
static struct {
    lv_obj_t *screen, *field, *next, *back, *preview, *error;
    lv_obj_t *homes[ENCLOSURE_COUNT];
    lv_obj_t *bubbles[sizeof(splash_bubbles) / sizeof(splash_bubbles[0])];
    lv_image_dsc_t bubble_images[sizeof(splash_bubbles) / sizeof(splash_bubbles[0])];
    lv_obj_t *splash_logo, *splash_glint;
    const lv_image_dsc_t *splash_backdrop;
    pet_profile_t profile;
    atomic_int save;
    setup_page_t page;
    uint32_t splash_start;
    bool returning, splash_refracted;
} setup;

static blob_appearance_t appearance;
typedef enum { EDIT_STYLE, EDIT_COLOR, EDIT_FINISH } editor_mode_t;
static struct {
    lv_obj_t *panel, *preview, *style_button, *color_button, *finish_button;
    lv_obj_t *parts[BLOB_PART_COUNT];
    lv_obj_t *options[EDITOR_PALETTE_SIZE];
    blob_appearance_t draft;
    blob_part_t part;
    int yaw, drag_x;
    editor_mode_t mode;
    bool pose_pending;
} editor;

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
    bool bounced;
    ball_phase_t phase;
} play = { .drawn_spin = 360 };

static struct {
    lv_obj_t *image;
    lv_obj_t *shadow;
    lv_obj_t *bubble;
    lv_obj_t *bubble_tail;
    lv_obj_t *name_tag;
    lv_point_t position, origin, target, last_tap;
    blob_pose_t pose;
    blob_face_t face;
    blob_expression_t reaction, idle_pose;
    uint32_t phase_start, travel_ms, pause_ms, reaction_start, rest_start, bubble_start, bubble_ms, tap_at;
    uint32_t pet_touch_at, idle_pose_start;
    int scale, energy, sit, distance, heading, step_length;
    int walks_until_sit, pet_touches;
    bool pose_drawn, happy, exploring, resting, dashing, waving, tapped, voice_active, play_refused;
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

static void show_care_status(void);

static void change_happiness(int points)
{
    care.happiness = LV_CLAMP(0, care.happiness + points, 100);
    if (!lv_obj_has_flag(care.menu, LV_OBJ_FLAG_HIDDEN)) {
        show_care_status();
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

static void refuse_play(uint32_t now)
{
    if (!pet.play_refused) {
        change_happiness(-3);
        pet.play_refused = true;
    }
    if (active_reaction(now) != BLOB_ANXIOUS) {
        react(BLOB_ANXIOUS, now);
    }
    show_thought("I could use a rest.", now);
}

static blob_expression_t idle_mood(void)
{
    if (care.cleanliness <= LOW_CLEANLINESS) {
        return BLOB_DISGUSTED;
    }
    if (care.hunger >= SAD_HUNGER) {
        return BLOB_SAD;
    }
    return care.happiness <= LOW_HAPPINESS ? BLOB_LOW : BLOB_NEUTRAL;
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
    return idle_mood();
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
                case BLOB_LOW: reply = "I've been feeling down lately."; break;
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
        case 'T':
            reply = board_voice_text();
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
    pet_sfx_play(intent == 'O' || intent == 'U' ? PET_SFX_ERROR : PET_SFX_REPLY);
#if CONFIG_AEROCUB_SIMULATOR
    ESP_LOGI(TAG, "voice: reply %s", reply);
#endif
}

static void draw_pet(blob_pose_t pose, blob_face_t face)
{
    const int scale = scale_at(pet.position.y);
    // Keep the near-edge enlargement outside the raster so a stretched head still fits.
    const int zoom = LV_MAX(scale, LV_SCALE_NONE);
    const int raster_scale = LV_MIN(scale, LV_SCALE_NONE);
    const lv_image_dsc_t *sprite = pose.reach || pose.wave ? &blob_image : &compact_blob_image;
    const bool sprite_changed = lv_image_get_src(pet.image) != sprite;
    const int half_width = sprite->header.w / 2;
    if (sprite_changed) {
        lv_image_set_src(pet.image, sprite);
        lv_image_set_pivot(pet.image, half_width, BLOB_FEET_Y);
    }
    lv_image_set_scale(pet.shadow, scale);
    lv_obj_set_pos(pet.shadow, pet.position.x - SHADOW_W / 2 + 2,
                   pet.position.y - SHADOW_H / 2);
    lv_obj_set_pos(pet.image, pet.position.x - half_width, pet.position.y - BLOB_FEET_Y);
    lv_image_set_scale(pet.image, zoom);
    if (!pet.pose_drawn || sprite_changed || raster_scale != LV_MIN(pet.scale, LV_SCALE_NONE) ||
        (zoom > LV_SCALE_NONE && pet.scale <= LV_SCALE_NONE) ||
        memcmp(&pet.pose, &pose, sizeof(pose)) != 0) {
        blob_model_render_scaled(blob_pixels, sprite->header.w, pose, face, &appearance, raster_scale);
        if (zoom > LV_SCALE_NONE) {
            sprite_pad_edges(blob_pixels, sprite->header.w, BLOB_HEIGHT);
        }
        lv_obj_invalidate(pet.image);
        pet.pose_drawn = true;
        pet.pose = pose;
        pet.face = face;
    } else if (memcmp(&pet.face, &face, sizeof(face)) != 0) {
        blob_face_bounds_t bounds;
        blob_face_render(face, &bounds);
        if (bounds.x2 >= 0) {
            const int pad = zoom == LV_SCALE_NONE ? 0 : 2;
            const lv_area_t update = {
                .x1 = pet.position.x + (bounds.x1 - half_width) * zoom / LV_SCALE_NONE - pad,
                .y1 = pet.position.y + (bounds.y1 - BLOB_FEET_Y) * zoom / LV_SCALE_NONE - pad,
                .x2 = pet.position.x + (bounds.x2 - half_width) * zoom / LV_SCALE_NONE + pad,
                .y2 = pet.position.y + (bounds.y2 - BLOB_FEET_Y) * zoom / LV_SCALE_NONE + pad,
            };
            lv_obj_invalidate_area(pet.image, &update);
        }
        pet.face = face;
    }
    pet.scale = scale;

    const int settle = pose.sit * pose.sit * (3 * BLOB_SIT_MAX - 2 * pose.sit);
    const int model_height = 95 - BLOB_SIT_DROP * settle / (BLOB_SIT_MAX * BLOB_SIT_MAX * BLOB_SIT_MAX);
    const int head = pet.position.y - model_height * pet.scale / LV_SCALE_NONE;
    const bool walking = pet.travel_ms && !pose.sit;
    lv_obj_set_flag(pet.name_tag, LV_OBJ_FLAG_HIDDEN, !walking);
    if (walking) {
        const int width = lv_obj_get_width(pet.name_tag);
        lv_obj_set_pos(pet.name_tag, LV_CLAMP(6, pet.position.x - width / 2, ENCLOSURE_PIXELS - width - 6),
                       head - 30);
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
    const int top = head - height - (walking ? 37 : 12);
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
    const int angle = play.spin / LV_SCALE_NONE;
    if (play.drawn_spin != angle) {
        beach_ball_render(ball_pixels, angle);
        lv_obj_invalidate(play.image);
        play.drawn_spin = angle;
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
    play.bounced = false;
    if (phase == BALL_OUTBOUND) {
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
    pet_sfx_play(PET_SFX_THROW);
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
    // beach_ball_motion lands the first, biggest bounce at half the roll time.
    if (!play.bounced && elapsed >= play.roll_ms / 2) {
        play.bounced = true;
        pet_sfx_play(PET_SFX_PLAY_BOUNCE);
    }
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
    play.spin = (play.spin + direction * travelled * 57 * LV_SCALE_NONE / LV_MAX(1, play.radius)) %
                (360 * LV_SCALE_NONE);
    play.position = next;
    draw_ball(beach_ball_motion(elapsed, play.roll_ms, play.bounce_peak));
    if (elapsed < play.roll_ms) {
        return;
    }
    if (play.phase == BALL_RETURNING) {
        play.phase = BALL_READY;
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
    care.needs_tick += (uint32_t)minutes * NEEDS_MINUTE_MS;
    // Count only the elapsed minute boundaries at or beyond each need threshold.
    const int hungry_minutes = LV_MAX(0, minutes - LV_MAX(0, SAD_HUNGER - 1 - care.hunger));
    const int dirty_minutes = LV_MAX(0, minutes - LV_MAX(0, care.cleanliness - LOW_CLEANLINESS - 1));
    care.hunger = LV_MIN(100, care.hunger + minutes);
    care.cleanliness = LV_MAX(0, care.cleanliness - minutes);
    change_happiness(-hungry_minutes - dirty_minutes);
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
    if (tired) {
        pet_sfx_play(PET_SFX_YAWN);
    }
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
            care.bond = LV_MIN(100, care.bond + 4);
            care.cleanliness = LV_MAX(0, care.cleanliness - 15);
            change_happiness(12);
            roll_ball(play.home, BALL_RETURNING, now);
            pet_sfx_play(PET_SFX_PLAY_RETURN);
            report_care("play");
        }
        if (care.action == CARE_FEED) {
            care.started = now;
            pet.pause_ms = CARE_MS + 450;
            pet_sfx_play(PET_SFX_CRUNCH);
        }
        if (pet.exploring && --pet.walks_until_sit == 0) {
            settle(now, pet.energy <= 24);
        }
    }
    if (pet.resting) {
        const uint32_t rest_age = now - pet.rest_start;
        if (rest_age >= REST_MS) {
            pet.resting = false;
            const int recovery = care.happiness <= LOW_HAPPINESS ? 18 : 24;
            pet.energy = LV_MIN(100, pet.energy + recovery);
            pet.play_refused = false;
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
        const int zoom = LV_MAX(pet.scale, LV_SCALE_NONE);
        const int grip = care_progress(age - (DEW_GRASP_MS - 90), 90);
        x += (pet.position.x + palm_x * zoom / LV_SCALE_NONE - x) * grip / PROGRESS_MAX;
        y += (pet.position.y + palm_y * zoom / LV_SCALE_NONE - y) * grip / PROGRESS_MAX;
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
            const bool hungry = care.hunger >= SAD_HUNGER;
            care.hunger = LV_MAX(0, care.hunger - 25);
            end_care();
            change_happiness(hungry && care.hunger < SAD_HUNGER ? 4 : 0);
            show_thought("That was refreshing!", now);
            report_care("feed");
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
    if (pose->sit || pet.travel_ms) {
        return;
    }
    uint32_t age = reacting ? now - pet.reaction_start : now - pet.phase_start;
    if (!reacting && (expression == BLOB_SAD || expression == BLOB_DISGUSTED || expression == BLOB_LOW)) {
        if (pet.idle_pose != expression) {
            pet.idle_pose = expression;
            pet.idle_pose_start = now;
        }
        age = now - pet.idle_pose_start;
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
        case BLOB_SAD:
        case BLOB_LOW: {
            const int slump = reacting ? ease * PROGRESS_MAX / LV_TRIGO_SIN_MAX :
                              care_progress(LV_MIN(age, 650U), 650);
            pose->squash = (expression == BLOB_LOW ? 6 : 5) * slump / PROGRESS_MAX;
            pose->bank = (expression == BLOB_LOW ? -1 : -4) * slump / PROGRESS_MAX;
            break;
        }
        case BLOB_ANGRY: {
            const int shake = lv_trigo_sin(phase * 2) * ease / LV_TRIGO_SIN_MAX;
            pose->squash = LV_MAX(pose->squash, 3 * ease / LV_TRIGO_SIN_MAX);
            pose->scoop = 5 * ease / LV_TRIGO_SIN_MAX;
            pose->bank = LV_CLAMP(-5, pose->bank + 5 * shake / LV_TRIGO_SIN_MAX, 5);
            break;
        }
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
        const uint32_t age = LV_MIN(now - pet.rest_start, REST_MS);
        const int fade = LV_MIN(age, REST_MS - age);
        const int resting_blink = (7 * care_progress(fade, 600) + PROGRESS_MAX / 2) / PROGRESS_MAX;
        face.blink = LV_MAX(face.blink, resting_blink);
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
        change_happiness(6);
        thought = "A neighbor came to visit!";
        pet_sfx_play(PET_SFX_WAVE);
        ESP_LOGI(TAG, "neighbor: joined");
    }
    if (events & PET_LINK_SENT) {
        thought = "I waved to my neighbor!";
        ESP_LOGI(TAG, "neighbor: sent");
    }
    if (events & PET_LINK_RECEIVED) {
        thought = "My neighbor says hi!";
        pet_sfx_play(PET_SFX_WAVE);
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

static void draw_customize_preview(void);
static void close_customize(bool apply);

static void wander(lv_timer_t *timer)
{
    const uint32_t now = lv_tick_get();
    const unsigned buttons = board_io_take_presses();
    if (buttons & BOARD_BOOT_PRESSED) {
        ESP_LOGI(TAG, "button: BOOT");
        if (editor.panel) {
            close_customize(false);
        }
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
        pet_sfx_play(PET_SFX_ERROR);
    }
    if (console_input >= 0) {
        char samples[16];
        const int count = read(console_input, samples, sizeof(samples));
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
    // Starts true so a pet that boots already full stays quiet until it earns it again.
    static bool all_full = true;
    const bool full = care.hunger == 0 && care.happiness >= 100 && care.cleanliness >= 100;
    if (full && !all_full) {
        show_thought("I feel amazing!", now);
        pet_sfx_play(PET_SFX_ASTONISHED);
    }
    all_full = full;
    static uint32_t snapshot_at;
    if (now - snapshot_at >= 1000) {
        // The relay forwards this with each question so the agent's LLM can answer from the pet's live state.
        snapshot_at = now;
        char state[112];
        snprintf(state, sizeof(state), "hunger=%d;clean=%d;happy=%d;energy=%d;home=%s;name=%s",
                 care.hunger, care.cleanliness, care.happiness, pet.energy, current_enclosure()->name,
                 setup.profile.name);
        board_voice_set_snapshot(state);
    }
    if (pet.idle_pose != BLOB_NEUTRAL && pet.idle_pose != idle_mood()) {
        pet.idle_pose = BLOB_NEUTRAL;
    }
    bool wave_started, direct_gaze;
    const int wave = attention_wave(now, &wave_started, &direct_gaze);
    blob_pose_t pose = {0};
    if (wave_started) {
        end_care();
        pet.travel_ms = 0;
        pet.resting = false;
        show_thought("Hi, I see you!", now);
        pet_sfx_play(PET_SFX_WAVE);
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
    const bool ball_rolling = care.action == CARE_PLAY &&
                              (play.phase == BALL_OUTBOUND || play.phase == BALL_RETURNING);
    const bool animating = ball_rolling || (pet.travel_ms && !pose.sit);
    const uint32_t period = animating ? ACTIVE_MOTION_MS : MOTION_MS;
    const int turn = (pose.yaw - pet.pose.yaw + 540) % 360 - 180;
    int turn_step = LV_CLAMP(4, (abs(turn) + 2) / 3, 16);
    if (animating) {
        turn_step = (turn_step * ACTIVE_MOTION_MS + TURN_REFERENCE_MS / 2) / TURN_REFERENCE_MS;
    }
    pose.yaw = (pet.pose.yaw + LV_CLAMP(-turn_step, turn, turn_step) + 540) % 360 - 180;
    const blob_face_t face = expression_at(expression, now, direct_gaze);
    if (period != motion_period) {
        motion_period = period;
        lv_timer_set_period(timer, period);
    }
    if (editor.panel) {
        // The editor uses the same raster buffer while the enclosure continues to run.
        pet.pose = pose;
        pet.face = face;
        pet.scale = scale_at(pet.position.y);
        if (editor.pose_pending) {
            draw_customize_preview();
            lv_timer_ready(refresh_timer);
        }
        return;
    }
    draw_pet(pose, face);
    if (care.action == CARE_FEED) {
        draw_dew(pose.scoop, now);
    }
    if (animating) {
        // Present the dirty regions from this update in the same LVGL pass.
        lv_timer_ready(refresh_timer);
    }
}

static void pet_tapped(void)
{
#if AEROCUB_PET_LINK
    pet_link_greet();
#endif
    const uint32_t now = lv_tick_get();
    if (now - pet.pet_touch_at >= PET_TAP_CHAIN_MS) {
        pet.pet_touches = 0;
    }
    pet.pet_touch_at = now;
    if (pet.pet_touches == 3) {
        return;
    }
    if (++pet.pet_touches == 3) {
        change_happiness(-8);
        react(BLOB_ANGRY, now);
        show_thought("Easy. I need a moment.", now);
        pet_sfx_play(PET_SFX_ANGRY);
        ESP_LOGI(TAG, "touch: angry happiness=%d", care.happiness);
        return;
    }
    pet.happy = !pet.happy;
    react(pet.happy ? BLOB_SMILING : BLOB_CURIOUS, now);
    const char *thought = pet.energy <= 24 ? "I could use a rest." :
                          pet.happy ? "That made me happy!" : "I wonder what is over there.";
    show_thought(thought, now);
    pet_sfx_play(pet.happy ? PET_SFX_HAPPY : PET_SFX_CURIOUS);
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
                refuse_play(now);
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
    const int zoom = LV_MAX(pet.scale, LV_SCALE_NONE);
    const lv_image_dsc_t *sprite = lv_image_get_src(pet.image);
    const int width = sprite->header.w;
    const int x = (point.x - pet.position.x) * LV_SCALE_NONE / zoom + width / 2;
    const int y = (point.y - pet.position.y) * LV_SCALE_NONE / zoom + BLOB_FEET_Y;
    if (x >= 0 && x < width && y >= 0 && y < BLOB_HEIGHT &&
        sprite_alpha(blob_pixels, width * BLOB_HEIGHT)[y * width + x] != 0) {
        pet.tapped = false;
        pet_tapped();
        lv_timer_ready(motion_timer);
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
    pet_sfx_play(PET_SFX_RIPPLE);
    lv_timer_ready(motion_timer);
}

static void start_enclosure(unsigned index, const lv_image_dsc_t *image)
{
    habitat.index = index;
    lv_image_set_src(habitat.scene, image);
    const enclosure_t *place = current_enclosure();
    lv_obj_set_style_image_recolor(pet.shadow, lv_color_hex(place->ground_shadow), 0);
    lv_obj_set_style_image_recolor(care.prop_shadow, lv_color_hex(place->ground_shadow), 0);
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
    lv_obj_add_flag(pet.bubble, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(pet.bubble_tail, LV_OBJ_FLAG_HIDDEN);
    draw_pet((blob_pose_t){0}, (blob_face_t){0});
    ESP_LOGI(TAG, "enclosure: %s", place->name);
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

enum { EDITOR_MARGIN = 24, EDITOR_WIDTH = ENCLOSURE_PIXELS - 2 * EDITOR_MARGIN, EDITOR_GAP = 8 };

static lv_obj_t *care_button(lv_obj_t *parent, const char *text, int width);
static void show_setup(setup_page_t page);

static lv_obj_t *editor_button(lv_obj_t *parent, const char *text, int width)
{
    lv_obj_t *button = care_button(parent, text, width);
    lv_obj_set_style_border_width(button, 3, LV_STATE_CHECKED);
    lv_obj_set_style_border_color(button, lv_color_hex(0x226077), LV_STATE_CHECKED);
    lv_obj_set_style_border_opa(button, LV_OPA_COVER, LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(button, lv_color_hex(0xBBECF2), LV_STATE_PRESSED);
    return button;
}

static void draw_customize_preview(void)
{
    const blob_pose_t pose = {.yaw = editor.yaw};
    blob_model_render(blob_pixels, pose, (blob_face_t){.expression = BLOB_SMILING}, &editor.draft);
    sprite_pad_edges(blob_pixels, BLOB_WIDTH, BLOB_HEIGHT);
    lv_obj_invalidate(editor.preview);
    editor.pose_pending = false;
}

static void show_customize_options(void)
{
    const blob_part_options_t *part = &blob_parts[editor.part];
    const bool base = editor.part == BLOB_PART_COLOR;
    const unsigned mask = 1u << editor.part;
    const bool can_finish = editor.finish_button && (mask & BLOB_METAL_MASK);
    if ((base || !can_finish) && editor.mode == EDIT_FINISH) {
        editor.mode = EDIT_STYLE;
    }
    const bool tint = !base && editor.mode == EDIT_COLOR;
    const bool finish = editor.mode == EDIT_FINISH;
    const unsigned count = finish ? 2 : tint ? EDITOR_PALETTE_SIZE : part->count;
    const unsigned selected = finish ? (editor.draft.metal_parts & mask) != 0 :
                              tint ? editor.draft.tint[editor.part] : editor.draft.choice[editor.part];
    const int width = (EDITOR_WIDTH - (count - 1) * EDITOR_GAP) / count;
    lv_obj_set_state(editor.style_button, LV_STATE_DISABLED, base);
    lv_obj_set_state(editor.style_button, LV_STATE_CHECKED, !base && !tint && !finish);
    lv_obj_set_state(editor.color_button, LV_STATE_CHECKED, base || tint);
    if (editor.finish_button) {
        lv_obj_set_state(editor.finish_button, LV_STATE_DISABLED, !can_finish);
        lv_obj_set_state(editor.finish_button, LV_STATE_CHECKED, finish);
    }
    for (unsigned i = 0; i < BLOB_PART_COUNT; i++) {
        lv_obj_set_state(editor.parts[i], LV_STATE_CHECKED, i == editor.part);
    }
    for (unsigned i = 0; i < EDITOR_PALETTE_SIZE; i++) {
        lv_obj_t *button = editor.options[i];
        lv_obj_set_flag(button, LV_OBJ_FLAG_HIDDEN, i >= count);
        if (i >= count) {
            continue;
        }
        lv_obj_set_size(button, width, 46);
        lv_obj_set_pos(button, EDITOR_MARGIN + i * (width + EDITOR_GAP), 418);
        uint32_t swatch = 0xA7DBE9;
        const char *name;
        if (finish) {
            name = i ? "Metal" : "Organic";
            swatch = i ? 0xABC0CE : 0x87DDBE;
        } else if (tint) {
            name = "Default";
            if (i) {
                swatch = blob_swatches[i - 1];
                name = blob_parts[BLOB_PART_COLOR].options[i - 1];
            } else if (editor.part >= BLOB_PART_BODY) {
                swatch = blob_swatches[editor.draft.choice[BLOB_PART_COLOR]];
            }
        } else {
            name = part->options[i];
            if (base) {
                swatch = blob_swatches[i];
            }
        }
        const lv_color_t shade = lv_color_hex(swatch);
        lv_obj_set_style_bg_color(button, lv_color_mix(shade, lv_color_white(), LV_OPA_40), 0);
        lv_obj_set_style_bg_grad_color(button, shade, 0);
        lv_obj_set_state(button, LV_STATE_CHECKED, i == selected);
        lv_label_set_text_static(lv_obj_get_child(button, 0), name);
    }
}

static void choose_customize_part(lv_event_t *event)
{
    editor.part = (blob_part_t)(uintptr_t)lv_event_get_user_data(event);
    pet_sfx_play(PET_SFX_TAP);
    show_customize_options();
}

static void choose_customize_option(lv_event_t *event)
{
    const unsigned option = (uintptr_t)lv_event_get_user_data(event);
    if (editor.mode == EDIT_FINISH) {
        const unsigned mask = 1u << editor.part;
        editor.draft.metal_parts = (editor.draft.metal_parts & ~mask) | (option ? mask : 0);
    } else {
        const bool tint = editor.part != BLOB_PART_COLOR && editor.mode == EDIT_COLOR;
        uint8_t *value = tint ? &editor.draft.tint[editor.part] : &editor.draft.choice[editor.part];
        *value = option;
    }
    pet_sfx_play(PET_SFX_TAP);
    show_customize_options();
    draw_customize_preview();
}

static void choose_customize_mode(lv_event_t *event)
{
    if (editor.part != BLOB_PART_COLOR) {
        editor.mode = (editor_mode_t)(uintptr_t)lv_event_get_user_data(event);
        pet_sfx_play(PET_SFX_TAP);
        show_customize_options();
    }
}

static void turn_customize_preview(int amount)
{
    editor.yaw = (editor.yaw + amount) % 360;
    editor.pose_pending = true;
}

static void drag_customize_preview(lv_event_t *event)
{
    lv_point_t point;
    lv_indev_get_point(lv_indev_active(), &point);
    if (lv_event_get_code(event) == LV_EVENT_PRESSED) {
        editor.drag_x = point.x;
    } else if (abs(point.x - editor.drag_x) >= 2) {
        turn_customize_preview(2 * (point.x - editor.drag_x));
        editor.drag_x = point.x;
    }
}

static void click_customize_turn(lv_event_t *event)
{
    pet_sfx_play(PET_SFX_TAP);
    turn_customize_preview((intptr_t)lv_event_get_user_data(event) ? 45 : -45);
}

static void close_customize(bool apply)
{
    if (apply) {
        const unsigned previous_color = appearance.choice[BLOB_PART_COLOR];
        appearance = editor.draft;
        const uint8_t *part = appearance.choice;
        if (part[BLOB_PART_COLOR] != previous_color) {
            ESP_LOGI(TAG, "color: %s", blob_parts[BLOB_PART_COLOR].options[part[BLOB_PART_COLOR]]);
        }
        ESP_LOGI(TAG, "customize: applied eyes=%u mouth=%u body=%u arms=%u hands=%u feet=%u color=%u",
                 part[BLOB_PART_EYES], part[BLOB_PART_MOUTH], part[BLOB_PART_BODY], part[BLOB_PART_ARMS],
                 part[BLOB_PART_HANDS], part[BLOB_PART_FEET], part[BLOB_PART_COLOR]);
        const uint8_t *tint = appearance.tint;
        ESP_LOGI(TAG, "part colors: eyes=%u mouth=%u body=%u arms=%u hands=%u feet=%u",
                 tint[BLOB_PART_EYES], tint[BLOB_PART_MOUTH], tint[BLOB_PART_BODY], tint[BLOB_PART_ARMS],
                 tint[BLOB_PART_HANDS], tint[BLOB_PART_FEET]);
    } else {
        ESP_LOGI(TAG, "customize: cancelled");
    }
    pet_sfx_play(apply ? PET_SFX_CONFIRM : PET_SFX_MENU_CLOSE);
    pet.pose_drawn = false;
    draw_pet(pet.pose, pet.face);
    if (care.action == CARE_FEED) {
        draw_dew(pet.pose.scoop, lv_tick_get());
    }
    lv_obj_delete(editor.panel);
    editor.panel = NULL;
}

static void click_customize_done(lv_event_t *event)
{
    const bool apply = lv_event_get_user_data(event) != NULL;
    if (setup.page == SETUP_APPEARANCE) {
        setup.profile.appearance = editor.draft;
        pet_sfx_play(PET_SFX_TAP);
        show_setup(apply ? SETUP_NAME : SETUP_KIND);
    } else {
        close_customize(apply);
    }
}

static void build_customize(lv_obj_t *screen, bool creating)
{
    editor.draft = creating ? setup.profile.appearance : appearance;
    editor.part = BLOB_PART_COLOR;
    editor.mode = EDIT_STYLE;
    editor.yaw = 12;
    lv_obj_t *panel = lv_obj_create(screen);
    editor.panel = panel;
    shape(panel, 0xDFF9FC, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_grad_color(panel, lv_color_hex(0x8DCED8), 0);
    lv_obj_set_style_bg_grad_dir(panel, LV_GRAD_DIR_VER, 0);
    lv_obj_set_size(panel, lv_pct(100), lv_pct(100));
    lv_obj_add_flag(panel, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *title = label(panel, creating ? "Appearance" : "Customize", 0x153B45);
    lv_obj_set_style_text_letter_space(title, 1, 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 30);
    lv_obj_t *cancel = editor_button(panel, creating ? "Back" : "Cancel", 92);
    lv_obj_set_pos(cancel, EDITOR_MARGIN, 18);
    lv_obj_add_event_cb(cancel, click_customize_done, LV_EVENT_CLICKED, NULL);
    lv_obj_t *apply = editor_button(panel, creating ? "Next" : "Apply", 92);
    lv_obj_set_pos(apply, ENCLOSURE_PIXELS - EDITOR_MARGIN - 92, 18);
    lv_obj_set_style_bg_grad_color(apply, lv_color_hex(0x81DDBE), 0);
    lv_obj_add_event_cb(apply, click_customize_done, LV_EVENT_CLICKED, (void *)1);

    lv_obj_t *stage = lv_obj_create(panel);
    aqua_glass(stage, lv_color_hex(0xF7FFFF), lv_color_hex(0xC1E8EE), 22);
    lv_obj_set_size(stage, EDITOR_WIDTH, 180);
    lv_obj_set_pos(stage, EDITOR_MARGIN, 74);
    lv_obj_add_flag(stage, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(stage, drag_customize_preview, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(stage, drag_customize_preview, LV_EVENT_PRESSING, NULL);

    lv_obj_t *shadow = make_ground_shadow(stage);
    lv_obj_set_style_image_recolor(shadow, lv_color_hex(0x22677A), 0);
    lv_image_set_scale(shadow, 320);
    lv_obj_set_pos(shadow, EDITOR_WIDTH / 2 - SHADOW_W / 2, 130 - SHADOW_H / 2);
    editor.preview = lv_image_create(stage);
    lv_image_set_src(editor.preview, &blob_image);
    lv_image_set_pivot(editor.preview, BLOB_WIDTH / 2, BLOB_FEET_Y);
    lv_image_set_scale(editor.preview, 320);
    lv_obj_set_pos(editor.preview, EDITOR_WIDTH / 2 - BLOB_WIDTH / 2, 130 - BLOB_FEET_Y);
    lv_obj_remove_flag(editor.preview, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_align(label(stage, "Drag to rotate", 0x204D5C), LV_ALIGN_BOTTOM_MID, 0, -10);

    lv_obj_t *left = editor_button(stage, LV_SYMBOL_LEFT, 46);
    lv_obj_align(left, LV_ALIGN_LEFT_MID, 12, -7);
    lv_obj_add_event_cb(left, click_customize_turn, LV_EVENT_CLICKED, NULL);
    lv_obj_t *right = editor_button(stage, LV_SYMBOL_RIGHT, 46);
    lv_obj_align(right, LV_ALIGN_RIGHT_MID, -12, -7);
    lv_obj_add_event_cb(right, click_customize_turn, LV_EVENT_CLICKED, (void *)1);

    for (unsigned i = 0; i < BLOB_PART_COUNT; i++) {
        const int count = i < 4 ? 4 : 3;
        const int width = (EDITOR_WIDTH - (count - 1) * EDITOR_GAP) / count;
        lv_obj_t *button = editor_button(panel, blob_parts[i].name, width);
        lv_obj_set_pos(button, EDITOR_MARGIN + (i % 4) * (width + EDITOR_GAP), i < 4 ? 263 : 313);
        lv_obj_add_event_cb(button, choose_customize_part, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        editor.parts[i] = button;
    }
    const bool hybrid = setup.profile.kind == PET_HYBRID;
    const int mode_width = hybrid ? (EDITOR_WIDTH - 2 * EDITOR_GAP) / 3 : (EDITOR_WIDTH - EDITOR_GAP) / 2;
    editor.style_button = editor_button(panel, "Style", mode_width);
    lv_obj_set_pos(editor.style_button, EDITOR_MARGIN, 366);
    lv_obj_set_style_opa(editor.style_button, LV_OPA_60, LV_STATE_DISABLED);
    lv_obj_add_event_cb(editor.style_button, choose_customize_mode, LV_EVENT_CLICKED, NULL);
    editor.color_button = editor_button(panel, "Color", mode_width);
    lv_obj_set_pos(editor.color_button, EDITOR_MARGIN + mode_width + EDITOR_GAP, 366);
    lv_obj_add_event_cb(editor.color_button, choose_customize_mode, LV_EVENT_CLICKED, (void *)EDIT_COLOR);
    editor.finish_button = NULL;
    if (hybrid) {
        editor.finish_button = editor_button(panel, "Finish", mode_width);
        lv_obj_set_pos(editor.finish_button, EDITOR_MARGIN + 2 * (mode_width + EDITOR_GAP), 366);
        lv_obj_set_style_opa(editor.finish_button, LV_OPA_60, LV_STATE_DISABLED);
        lv_obj_add_event_cb(editor.finish_button, choose_customize_mode, LV_EVENT_CLICKED, (void *)EDIT_FINISH);
    }

    for (unsigned i = 0; i < EDITOR_PALETTE_SIZE; i++) {
        editor.options[i] = editor_button(panel, "", 0);
        lv_obj_add_event_cb(editor.options[i], choose_customize_option, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
    }
    show_customize_options();
    draw_customize_preview();
}

static void open_customize(lv_event_t *event)
{
    lv_obj_add_flag(care.menu, LV_OBJ_FLAG_HIDDEN);
    build_customize(lv_obj_get_screen(lv_event_get_target_obj(event)), false);
    pet_sfx_play(PET_SFX_MENU_OPEN);
    ESP_LOGI(TAG, "customize: opened");
}

static void make_customize_button(lv_obj_t *screen)
{
    lv_obj_t *button = care_button(screen, "Customize", 122);
    lv_obj_align(button, LV_ALIGN_TOP_RIGHT, -40, 36);
    lv_obj_add_event_cb(button, open_customize, LV_EVENT_CLICKED, NULL);
}

static void toggle_care(lv_event_t *event)
{
    (void)event;
    const bool hidden = lv_obj_has_flag(care.menu, LV_OBJ_FLAG_HIDDEN);
    if (hidden) {
        show_care_status();
    }
    lv_obj_set_flag(care.menu, LV_OBJ_FLAG_HIDDEN, !hidden);
    pet_sfx_play(hidden ? PET_SFX_MENU_OPEN : PET_SFX_MENU_CLOSE);
    lv_timer_ready(refresh_timer);
}

static void choose_care(lv_event_t *event)
{
    const care_action_t action = (uintptr_t)lv_event_get_user_data(event);
    const uint32_t now = lv_tick_get();
    if (care.action == CARE_PLAY) {
        end_care();
        care.started = 0;
        if (action == CARE_PLAY) {
            change_happiness(-4);
            react(BLOB_SAD, now);
            show_thought("Aw, I was having fun.", now);
            pet_sfx_play(PET_SFX_PLAY_STOP);
            lv_obj_add_flag(care.menu, LV_OBJ_FLAG_HIDDEN);
            return;
        }
    }
    if (care.action != CARE_NONE || (care.started && now - care.started < CARE_MS)) {
        return;
    }
    lv_obj_add_flag(care.menu, LV_OBJ_FLAG_HIDDEN);
    if (action == CARE_PLAY && pet.energy <= 12) {
        refuse_play(now);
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
        pet_sfx_play(PET_SFX_FEED);
    } else {
        advance_needs(now);
        const bool dirty = care.cleanliness <= LOW_CLEANLINESS;
        care.cleanliness = 100;
        change_happiness(dirty ? 4 : 0);
        show_thought("Fresh and clean!", now);
        pet_sfx_play(PET_SFX_CLEAN);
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

static bool enter_enclosure(void)
{
    const lv_image_dsc_t *image = enclosure_image(setup.profile.enclosure);
    if (!image) {
        return false;
    }
    lv_obj_t *screen = setup.screen;
    lv_obj_clean(screen);
    shape(screen, 0x132F38, LV_OPA_COVER, 0);
    enclosure_release_previews(setup.profile.enclosure);
    setup.page = SETUP_DONE;
    appearance = setup.profile.appearance;

    habitat.scene = lv_image_create(screen);
    lv_indev_t *touch = bsp_display_get_input_dev();
    if (touch) {
        lv_obj_add_flag(habitat.scene, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(habitat.scene, habitat_tapped, LV_EVENT_CLICKED, NULL);
    }
    pet.shadow = make_ground_shadow(screen);
    pet.image = lv_image_create(screen);
    lv_obj_remove_flag(pet.image, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    pet.name_tag = label(screen, setup.profile.name, 0xF4FFFF);
    lv_obj_set_style_text_font(pet.name_tag, &lv_font_montserrat_14, 0);
    lv_obj_set_style_bg_color(pet.name_tag, lv_color_hex(0x063744), 0);
    lv_obj_set_style_bg_opa(pet.name_tag, LV_OPA_70, 0);
    lv_obj_set_style_radius(pet.name_tag, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(pet.name_tag, 8, 0);
    lv_obj_set_style_pad_ver(pet.name_tag, 4, 0);
    lv_obj_update_layout(pet.name_tag);

    make_bubble(screen);
    make_customize_button(screen);
    make_care_menu(screen);
#if AEROCUB_CAMERA
    lv_obj_t *camera_button = care_button(screen, "Camera", 104);
    lv_obj_align(camera_button, LV_ALIGN_BOTTOM_RIGHT, -34, -36);
    pet_camera_bind_preview(screen, camera_button);
#endif
    start_enclosure(setup.profile.enclosure, image);
    board_io_take_presses();
    lv_timer_set_cb(motion_timer, wander);
    motion_period = MOTION_MS;
    lv_timer_set_period(motion_timer, motion_period);
#if CONFIG_AEROCUB_SIMULATOR
    const pet_profile_t *profile = &setup.profile;
    ESP_LOGI(TAG, "profile: %s kind=%u metal=%02x body=%u", profile->name, profile->kind,
             profile->appearance.metal_parts, profile->appearance.choice[BLOB_PART_BODY]);
    if (!setup.returning) {
        ESP_LOGI(TAG, "budget: setup internal=%zu", heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    }
#endif
    ESP_LOGI(TAG, "%s", touch ? "ready: enclosure touch enabled" : "ready: display only");
    return true;
}

static void setup_navigate(lv_event_t *event)
{
    pet_sfx_play(PET_SFX_TAP);
    show_setup((setup_page_t)(uintptr_t)lv_event_get_user_data(event));
}

static lv_obj_t *setup_button(lv_obj_t *parent, const char *caption, int width, int x, int y,
                             lv_event_cb_t click, unsigned action)
{
    lv_obj_t *button = editor_button(parent, caption, width);
    lv_obj_set_pos(button, x, y);
    lv_obj_add_event_cb(button, click, LV_EVENT_CLICKED, (void *)(uintptr_t)action);
    return button;
}

static void choose_kind(lv_event_t *event)
{
    const unsigned kind = (uintptr_t)lv_event_get_user_data(event);
    if (setup.profile.kind != kind) {
        setup.profile.kind = kind;
        setup.profile.appearance.metal_parts = kind == PET_INORGANIC ? BLOB_METAL_MASK :
                                               kind == PET_HYBRID ? 1u << BLOB_PART_BODY : 0;
    }
    pet_sfx_play(PET_SFX_TAP);
    show_setup(SETUP_APPEARANCE);
}

static const char *const upper_keys[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
    "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
    "A", "S", "D", "F", "G", "H", "J", "K", "L", LV_SYMBOL_BACKSPACE, "\n",
    "Aa", "Z", "X", "C", "V", "B", "N", "M", "Space", "",
};
static const char *const lower_keys[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
    "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n",
    "a", "s", "d", "f", "g", "h", "j", "k", "l", LV_SYMBOL_BACKSPACE, "\n",
    "Aa", "z", "x", "c", "v", "b", "n", "m", "Space", "",
};

static void update_name(void)
{
    const char *name = setup.profile.name;
    const size_t length = strlen(name);
    lv_label_set_text_static(setup.field, length ? name : "Enter name");
    lv_obj_set_state(setup.next, LV_STATE_DISABLED, !length || name[length - 1] == ' ');
}

static void name_key(lv_event_t *event)
{
    lv_obj_t *keyboard = lv_event_get_target_obj(event);
    const char *key = lv_buttonmatrix_get_button_text(keyboard, lv_buttonmatrix_get_selected_button(keyboard));
    if (!key) {
        return;
    }
    char *name = setup.profile.name;
    const size_t length = strlen(name);
    if (strcmp(key, "Aa") == 0) {
        const char *const *map = lv_buttonmatrix_get_map(keyboard);
        lv_buttonmatrix_set_map(keyboard, map == upper_keys ? lower_keys : upper_keys);
        lv_buttonmatrix_set_button_width(keyboard, 38, 2);
        return;
    }
    if (strcmp(key, LV_SYMBOL_BACKSPACE) == 0) {
        if (length) {
            name[length - 1] = '\0';
        }
    } else if (length < PET_NAME_MAX && (length || key[1] == '\0')) {
        name[length] = key[1] ? ' ' : key[0];
        name[length + 1] = '\0';
    }
    pet_sfx_play(PET_SFX_TAP);
    update_name();
}

static void preview_home(unsigned index)
{
    setup.profile.enclosure = index;
    lv_image_set_src(setup.preview, NULL);
    enclosure_release_previews(index);
    const lv_image_dsc_t *image = enclosure_image(index);
    lv_image_set_src(setup.preview, image);
    lv_obj_set_state(setup.next, LV_STATE_DISABLED, !image);
    lv_label_set_text_static(setup.error, image ? "" : "Could not preview this home");
    for (unsigned i = 0; i < ENCLOSURE_COUNT; i++) {
        lv_obj_set_state(setup.homes[i], LV_STATE_CHECKED, i == index);
    }
}

static void choose_home(lv_event_t *event)
{
    pet_sfx_play(PET_SFX_TAP);
    preview_home((uintptr_t)lv_event_get_user_data(event));
}

static void save_profile_task(void *unused)
{
    (void)unused;
    const bool saved = pet_profile_save(&setup.profile);
    atomic_store(&setup.save, saved ? SAVE_OK : SAVE_FAILED);
    vTaskDelete(NULL);
}

static void create_pet(lv_event_t *event)
{
    (void)event;
    atomic_store(&setup.save, SAVE_WRITING);
    lv_obj_add_state(setup.next, LV_STATE_DISABLED);
    lv_obj_add_state(setup.back, LV_STATE_DISABLED);
    for (unsigned i = 0; i < ENCLOSURE_COUNT; i++) {
        lv_obj_add_state(setup.homes[i], LV_STATE_DISABLED);
    }
    lv_label_set_text_static(setup.error, "Saving...");
    if (xTaskCreate(save_profile_task, "pet_save", 3072, NULL, 4, NULL) != pdPASS) {
        atomic_store(&setup.save, SAVE_FAILED);
    }
}

static void render_splash_bubble(uint16_t *pixels, int size, const uint16_t *backdrop)
{
    uint8_t *mask = sprite_alpha(pixels, size * size);
    const float step = 2.0f / size;
    for (int y = 0; y < size; y++) {
        const float v = (y + 0.5f) * step - 1;
        for (int x = 0; x < size; x++) {
            const float u = (x + 0.5f) * step - 1;
            const float radius = u * u + v * v;
            uint16_t pixel = 0;
            uint8_t opacity = 0;
            if (radius < 1.0f) {
                const float sphere = sqrtf(1.0f - radius);
                const float light = render_max(0, 0.66f * sphere - 0.42f * u - 0.5f * v);
                const float top_x = u + 0.28f;
                const float top_y = v + 0.51f + 0.35f * u;
                const float window = render_max(0, 1.0f - 2.6f * top_x * top_x - 11.0f * top_y * top_y);
                const float lower_x = u - 0.22f;
                const float lower_y = v - 0.78f + 0.33f * u;
                const float reflected = render_max(0, 1.0f - 2.8f * lower_x * lower_x - 26.0f * lower_y * lower_y);
                const float rim = 1.0f - sphere;
                const float sheen = render_min(1.0f, window * window + 0.63f * reflected + 0.47f * rim * rim);
                float red = 21.0f + 76.0f * light + 40.0f * reflected;
                float green = 135.0f + 77.0f * light + 33.0f * reflected;
                float blue = 185.0f + 60.0f * light;
                red += (255.0f - red) * sheen;
                green += (255.0f - green) * sheen;
                blue += (255.0f - blue) * sheen;
                float alpha = render_min(255.0f, 45.0f + 144.0f * rim + 158.0f * sheen);
                if (backdrop) {
                    // A settled bubble can sample the scenery at its final position once.
                    const float lens = 0.54f + 0.46f * radius;
                    const int source_x = size / 2 + (int)((x - size / 2) * lens);
                    const int source_y = size / 2 + (int)((y - size / 2) * lens);
                    const uint16_t sample = backdrop[source_y * ENCLOSURE_PIXELS + source_x];
                    const float glass = alpha / 255.0f;
                    red = red * glass + (sample >> 11) * (255.0f / 31.0f) * (1.0f - glass);
                    green = green * glass + ((sample >> 5) & 63) * (255.0f / 63.0f) * (1.0f - glass);
                    blue = blue * glass + (sample & 31) * (255.0f / 31.0f) * (1.0f - glass);
                    alpha = 255.0f;
                }
                alpha *= render_min(1.0f, 34.0f * (1.0f - radius));
                opacity = alpha;
                pixel = sprite_rgb565(red, green, blue);
            }
            *pixels++ = pixel;
            *mask++ = opacity;
        }
    }
}

static void make_splash(lv_obj_t *screen)
{
    aqua_glass(screen, lv_color_hex(0xD2FBFF), lv_color_hex(0x28ACBE), 0);
    const lv_image_dsc_t *meadow = enclosure_image(0);
    setup.splash_backdrop = meadow;
    if (meadow) {
        lv_obj_t *scene = lv_image_create(screen);
        lv_image_set_src(scene, meadow);
    }

    // Native sizes keep the animation off the pixel transform path.
    uint16_t *pixels = blob_pixels;
    for (unsigned i = 0; i < sizeof(splash_bubbles) / sizeof(splash_bubbles[0]); i++) {
        const int size = splash_bubbles[i].size;
        render_splash_bubble(pixels, size, NULL);
        lv_image_dsc_t *image = &setup.bubble_images[i];
        *image = (lv_image_dsc_t){
            .header = {
                .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565A8,
                .w = size, .h = size, .stride = size * 2,
            },
            .data_size = size * size * 3, .data = (const uint8_t *)pixels,
        };
        pixels += SPRITE_WORDS(size * size);
        lv_obj_t *bubble = lv_image_create(screen);
        setup.bubbles[i] = bubble;
        lv_image_set_src(bubble, image);
        lv_obj_set_style_opa(bubble, LV_OPA_TRANSP, 0);
        lv_obj_set_pos(bubble, splash_bubbles[i].pond_x, splash_bubbles[i].pond_y);
    }

    lv_obj_t *glint = lv_obj_create(screen);
    setup.splash_glint = glint;
    shape(glint, 0, LV_OPA_TRANSP, 0);
    lv_obj_set_size(glint, 21, 21);
    lv_obj_t *ray = lv_obj_create(glint);
    shape(ray, 0xFFFFFF, LV_OPA_COVER, LV_RADIUS_CIRCLE);
    lv_obj_set_size(ray, 21, 3);
    lv_obj_center(ray);
    ray = lv_obj_create(glint);
    shape(ray, 0xFFFFFF, LV_OPA_COVER, LV_RADIUS_CIRCLE);
    lv_obj_set_size(ray, 3, 21);
    lv_obj_center(ray);
    lv_obj_set_style_opa(glint, LV_OPA_TRANSP, 0);

    lv_obj_t *logo = lv_obj_create(screen);
    setup.splash_logo = logo;
    aqua_glass(logo, lv_color_hex(0xF9FFFF), lv_color_hex(0x85DEEB), LV_RADIUS_CIRCLE);
    lv_obj_set_size(logo, 246, 64);
    lv_obj_set_pos(logo, 117, 278);
    lv_obj_set_style_bg_opa(logo, LV_OPA_90, 0);
    lv_obj_set_style_shadow_width(logo, 14, 0);
    lv_obj_set_style_shadow_offset_y(logo, 4, 0);
    lv_obj_set_style_shadow_color(logo, lv_color_hex(0x146559), 0);
    lv_obj_set_style_shadow_opa(logo, LV_OPA_40, 0);
    lv_obj_t *wordmark = label(logo, "Aerocub", 0x11485E);
    lv_obj_set_style_text_letter_space(wordmark, 2, 0);
    lv_obj_center(wordmark);
    lv_obj_update_layout(wordmark);
    lv_obj_set_style_transform_pivot_x(wordmark, lv_obj_get_width(wordmark) / 2, 0);
    lv_obj_set_style_transform_pivot_y(wordmark, lv_obj_get_height(wordmark) / 2, 0);
    lv_obj_set_style_transform_scale_x(wordmark, 448, 0);
    lv_obj_set_style_transform_scale_y(wordmark, 448, 0);
    lv_obj_set_style_opa(logo, LV_OPA_TRANSP, 0);
    setup.splash_start = lv_tick_get();
    ESP_LOGI(TAG, "setup: splash");
}

static void splash_opacity(lv_obj_t *obj, lv_opa_t opacity)
{
    if (lv_obj_get_style_opa(obj, 0) != opacity) {
        lv_obj_set_style_opa(obj, opacity, 0);
    }
}

static void animate_splash(int age)
{
    for (unsigned i = 0; i < sizeof(splash_bubbles) / sizeof(splash_bubbles[0]); i++) {
        const int elapsed = LV_CLAMP(0, age - splash_bubbles[i].start, splash_bubbles[i].duration);
        if (!elapsed) {
            continue;
        }
        const int t = elapsed * PROGRESS_MAX / splash_bubbles[i].duration;
        const int rise = t * t / PROGRESS_MAX * (3 * PROGRESS_MAX - 2 * t) / PROGRESS_MAX;
        const int drift = 16 * lv_trigo_sin(t * 180 / PROGRESS_MAX) / LV_TRIGO_SIN_MAX;
        const int x = splash_bubbles[i].pond_x + (splash_bubbles[i].sky_x - splash_bubbles[i].pond_x) *
                      rise / PROGRESS_MAX + drift;
        const int y = splash_bubbles[i].pond_y + (splash_bubbles[i].sky_y - splash_bubbles[i].pond_y) *
                      rise / PROGRESS_MAX;
        lv_obj_set_pos(setup.bubbles[i], x, y);
        splash_opacity(setup.bubbles[i], LV_MIN(elapsed, 430) * LV_OPA_COVER / 430);
    }
    if (setup.splash_backdrop && !setup.splash_refracted &&
        age >= splash_bubbles[SPLASH_HERO].start + splash_bubbles[SPLASH_HERO].duration) {
        const lv_image_dsc_t *hero = &setup.bubble_images[SPLASH_HERO];
        const uint16_t *background = (const uint16_t *)setup.splash_backdrop->data;
        background += splash_bubbles[SPLASH_HERO].sky_y * ENCLOSURE_PIXELS + splash_bubbles[SPLASH_HERO].sky_x;
        render_splash_bubble((uint16_t *)hero->data, SPLASH_ORB, background);
        lv_obj_invalidate(setup.bubbles[SPLASH_HERO]);
        setup.splash_refracted = true;
    }
    const int highlight = LV_CLAMP(0, age - 2240, 550);
    const int glow = LV_MIN(highlight, 550 - highlight) * LV_OPA_COVER / 275;
    if (glow) {
        lv_obj_t *orb = setup.bubbles[SPLASH_HERO];
        lv_obj_set_pos(setup.splash_glint, lv_obj_get_x(orb) + 12 + highlight * 67 / 550,
                       lv_obj_get_y(orb) + 32 - glow / 24);
    }
    splash_opacity(setup.splash_glint, glow);
    splash_opacity(setup.splash_logo, LV_CLAMP(0, age - 1450, 650) * LV_OPA_COVER / 650);
}

static void show_setup(setup_page_t page)
{
    lv_obj_t *screen = setup.screen;
    lv_obj_clean(screen);
    if (setup.page == SETUP_HOME || setup.page == SETUP_SPLASH) {
        enclosure_release_previews(ENCLOSURE_COUNT);
    }
    editor.panel = NULL;
    setup.page = page;
    if (page == SETUP_APPEARANCE) {
        build_customize(screen, true);
        return;
    }
    aqua_glass(screen, lv_color_hex(0xF0FFFF), lv_color_hex(0x6FBBCD), 0);
    if (page == SETUP_KIND) {
        lv_obj_align(label(screen, "Create Pet", 0x153B45), LV_ALIGN_TOP_MID, 0, 83);
        lv_obj_align(label(screen, "Choose a material", 0x153B45), LV_ALIGN_TOP_MID, 0, 120);
        static const char *const names[] = {"Organic", "Inorganic", "Hybrid"};
        for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
            lv_obj_t *button = setup_button(screen, names[i], 280, 100, 171 + 69 * i, choose_kind, i);
            lv_obj_set_state(button, LV_STATE_CHECKED, i == setup.profile.kind);
        }
        ESP_LOGI(TAG, "setup: create pet");
    } else if (page == SETUP_NAME) {
        lv_obj_align(label(screen, "Name your pet", 0x153B45), LV_ALIGN_TOP_MID, 0, 33);
        setup_button(screen, "Back", 92, 24, 18, setup_navigate, SETUP_APPEARANCE);
        setup.next = setup_button(screen, "Next", 92, 364, 18, setup_navigate, SETUP_HOME);
        lv_obj_set_style_opa(setup.next, LV_OPA_60, LV_STATE_DISABLED);
        lv_obj_t *field = lv_obj_create(screen);
        aqua_glass(field, lv_color_hex(0xF7FFFF), lv_color_hex(0xD7F4F4), 20);
        lv_obj_set_size(field, EDITOR_WIDTH, 72);
        lv_obj_set_pos(field, 24, 99);
        setup.field = label(field, "", 0x153B45);
        lv_obj_center(setup.field);
        update_name();
        lv_obj_t *keyboard = lv_buttonmatrix_create(screen);
        aqua_glass(keyboard, lv_color_hex(0xDBF5F7), lv_color_hex(0x89D0D9), 16);
        lv_obj_add_flag(keyboard, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(keyboard, EDITOR_WIDTH, 236);
        lv_obj_set_pos(keyboard, 24, 191);
        lv_obj_set_style_pad_all(keyboard, 8, 0);
        lv_obj_set_style_pad_gap(keyboard, 4, 0);
        lv_obj_set_style_radius(keyboard, 8, LV_PART_ITEMS);
        lv_obj_set_style_bg_opa(keyboard, LV_OPA_COVER, LV_PART_ITEMS);
        lv_obj_set_style_bg_color(keyboard, lv_color_hex(0xF6FFFF), LV_PART_ITEMS);
        lv_obj_set_style_text_color(keyboard, lv_color_hex(0x153B45), LV_PART_ITEMS);
        lv_obj_set_style_text_font(keyboard, &lv_font_montserrat_18, LV_PART_ITEMS);
        lv_buttonmatrix_set_map(keyboard, upper_keys);
        lv_buttonmatrix_set_button_width(keyboard, 38, 2);
        lv_obj_add_event_cb(keyboard, name_key, LV_EVENT_VALUE_CHANGED, NULL);
    } else {
        setup.preview = lv_image_create(screen);
        lv_obj_t *toolbar = lv_obj_create(screen);
        aqua_glass(toolbar, lv_color_hex(0xF0FFFF), lv_color_hex(0x86CAD3), 22);
        lv_obj_set_size(toolbar, EDITOR_WIDTH, 148);
        lv_obj_set_pos(toolbar, EDITOR_MARGIN, 307);
        lv_obj_align(label(toolbar, "Choose a home", 0x153B45), LV_ALIGN_TOP_MID, 0, 13);
        const unsigned width = (EDITOR_WIDTH - 2 * EDITOR_MARGIN - 2 * EDITOR_GAP) / ENCLOSURE_COUNT;
        for (unsigned i = 0; i < ENCLOSURE_COUNT; i++) {
            setup.homes[i] = setup_button(toolbar, enclosures[i].name, width,
                                          EDITOR_MARGIN + i * (width + EDITOR_GAP), 42, choose_home, i);
        }
        setup.back = setup_button(screen, "Back", 92, 24, 18, setup_navigate, SETUP_NAME);
        setup.next = setup_button(toolbar, "Create Pet", 150, (EDITOR_WIDTH - 150) / 2, 96, create_pet, 0);
        setup.error = label(screen, "", 0xFFFFFF);
        lv_obj_set_style_bg_color(setup.error, lv_color_hex(0x153B45), 0);
        lv_obj_set_style_bg_opa(setup.error, LV_OPA_80, 0);
        lv_obj_align(setup.error, LV_ALIGN_CENTER, 0, 30);
        preview_home(setup.profile.enclosure);
    }
}

static void run_setup(lv_timer_t *timer)
{
    if (setup.page == SETUP_SPLASH) {
        if (!setup.splash_start) {
            make_splash(setup.screen);
            lv_obj_invalidate(setup.screen);
            return;
        }
        const int age = lv_tick_elaps(setup.splash_start);
        if (age < SPLASH_MS) {
            static bool chimed;
            // The audio worker starts after this timer, so wait a moment before the startup chime.
            if (!chimed && age >= 300) {
                chimed = true;
                pet_sfx_play(PET_SFX_STARTUP);
            }
            animate_splash(age);
            return;
        }
        ESP_LOGI(TAG, "setup: intro complete after %d ms", age);
        if (setup.returning) {
            if (!enter_enclosure()) {
                lv_obj_center(label(setup.screen, "Could not open enclosure", 0x153B45));
                lv_timer_pause(timer);
            }
        } else {
            show_setup(SETUP_KIND);
            lv_timer_set_period(timer, MOTION_MS);
        }
    } else if (setup.page == SETUP_APPEARANCE && editor.pose_pending) {
        draw_customize_preview();
    } else if (setup.page == SETUP_HOME) {
        const int saved = atomic_load(&setup.save);
        if (saved == SAVE_OK) {
            ESP_LOGI(TAG, "setup: profile saved");
            pet_sfx_play(PET_SFX_CONFIRM);
            enter_enclosure();
        } else if (saved == SAVE_FAILED) {
            atomic_store(&setup.save, SAVE_IDLE);
            lv_label_set_text_static(setup.error, "Save failed. Try again.");
            pet_sfx_play(PET_SFX_ERROR);
            lv_obj_remove_state(setup.next, LV_STATE_DISABLED);
            lv_obj_remove_state(setup.back, LV_STATE_DISABLED);
            for (unsigned i = 0; i < ENCLOSURE_COUNT; i++) {
                lv_obj_remove_state(setup.homes[i], LV_STATE_DISABLED);
            }
        }
    }
}

void app_main(void)
{
#if AEROCUB_CAMERA
    console_input = pet_usb_console_start();
#else
    if (fcntl(STDIN_FILENO, F_SETFL, O_NONBLOCK) == 0) console_input = STDIN_FILENO;
#endif
    setup.returning = pet_profile_load(&setup.profile);
    bsp_display_config_t config = BSP_DISPLAY_DEFAULT_CONFIG();
    // The adapter’s full-frame TE mode exceeds the BSP SPI transfer limit. Sync the first strip instead.
    config.tear_avoid_mode = ESP_LV_ADAPTER_TEAR_AVOID_MODE_NONE;
    config.buffer_height = 8;
    lv_display_t *display = bsp_display_start_with_config(&config);
    if (!display || !bsp_display_lock(1000)) {
        ESP_LOGE(TAG, "Display startup failed");
        return;
    }
    lv_display_add_event_cb(display, round_rows, LV_EVENT_INVALIDATE_AREA, NULL);
#if !CONFIG_AEROCUB_SIMULATOR && CONFIG_BSP_CO5300_ENABLE_TE
    enable_panel_sync(display);
#endif

#if CONFIG_AEROCUB_SIMULATOR
    const esp_lv_adapter_draw_bitmap_callbacks_t callbacks = {
        .custom_draw_bitmap = simulator_draw,
    };
    ESP_ERROR_CHECK(esp_lv_adapter_set_draw_bitmap_callbacks(display, &callbacks, NULL));
    lv_display_add_event_cb(display, simulator_refresh_done, LV_EVENT_REFR_READY, NULL);
#endif
    if (console_input < 0) {
        ESP_LOGE(TAG, "Voice console unavailable");
    }

    setup.screen = lv_display_get_screen_active(display);
    refresh_timer = lv_display_get_refr_timer(display);
    lv_timer_set_period(refresh_timer, DISPLAY_REFRESH_MS);
    lv_indev_t *touch = bsp_display_get_input_dev();
    if (touch) {
        lv_timer_set_period(lv_indev_get_read_timer(touch), TOUCH_POLL_MS);
    }
    shape(setup.screen, 0x124E69, LV_OPA_COVER, 0);
    motion_timer = lv_timer_create(run_setup, SPLASH_FRAME_MS, NULL);
    lv_timer_ready(motion_timer);
    bsp_display_unlock();
#if AEROCUB_CAMERA
    board_io_start(console_input);
    pet_camera_start(aerocub_report_direct_gaze, aerocub_report_hand_wave);
#else
    board_io_start(STDOUT_FILENO);
#endif
#if AEROCUB_PET_LINK
    pet_link_start();
#endif
#if CONFIG_AEROCUB_SIMULATOR
    ESP_LOGI(TAG, "budget: main_stack=%u", (unsigned)uxTaskGetStackHighWaterMark(NULL));
#endif
}
