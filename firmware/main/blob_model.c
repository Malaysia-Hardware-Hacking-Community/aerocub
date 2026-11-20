#include "blob_model.h"
#include "render_math.h"
#include "sprite_format.h"

#include <math.h>
#include <stdbool.h>
#include <string.h>

enum { SIDES = 24, LATITUDES = 10, ARM_RINGS = 9, FACE_PIXELS = 768, FACE_MARK = 0x8000 };

typedef enum { GEL, SHELL, CHASSIS, FACE, JOINT, VISOR, BOOT, GRIP } material_t;
typedef enum { OPEN_MESH, SOLID_MESH, SHELL_MESH, FACE_MESH } mesh_t;

typedef struct {
    float x, y, z;
} vec3_t;

typedef struct {
    float x, y, depth;
    float red, green, blue, alpha;
} vertex_t;

typedef struct {
    float y, width, depth;
} shell_ring_t;

const blob_part_options_t blob_parts[BLOB_PART_COUNT] = {
    [BLOB_PART_EYES] = {"Eyes", 3, {"Dots", "Tall", "Wide"}},
    [BLOB_PART_MOUTH] = {"Mouth", 3, {"Classic", "Soft", "Smirk"}},
    [BLOB_PART_BODY] = {"Body", 3, {"Classic", "Round", "Pear"}},
    [BLOB_PART_ARMS] = {"Arms", 3, {"Classic", "Slim", "Plush"}},
    [BLOB_PART_HANDS] = {"Hands", 3, {"Classic", "Mitts", "Round"}},
    [BLOB_PART_FEET] = {"Feet", 3, {"Stubs", "Paws", "Flippers"}},
    [BLOB_PART_COLOR] = {"Base", BLOB_COLOR_COUNT, {"Aqua", "Mint", "Lilac", "Peach"}},
};

const uint32_t blob_swatches[BLOB_COLOR_COUNT] = {0x88E3F0, 0xA5EBC4, 0xDAC2F1, 0xFFC6AA};

static const shell_ring_t classic_shell[] = {
    {  4,  0,  0},
    {  5, 15, 13},
    {  8, 22, 18},
    { 13, 27, 22},
    { 19, 31, 25},
    { 27, 34, 27},
    { 36, 35, 28},
    { 47, 35, 28},
    { 58, 35, 28},
    { 67, 34, 27},
    { 75, 31, 25},
    { 82, 26, 21},
    { 88, 19, 16},
    { 92, 11,  9},
    { 94,  0,  0},
};

enum { SHELL_RINGS = sizeof(classic_shell) / sizeof(classic_shell[0]) };

static const shell_ring_t round_shell[] = {
    { 4,  0,  0}, { 5, 15, 14}, { 8, 20, 18}, {13, 25, 22}, {19, 30, 26},
    {27, 35, 30}, {36, 39, 33}, {47, 41, 34}, {58, 41, 34}, {67, 38, 32},
    {75, 34, 29}, {82, 29, 24}, {88, 22, 19}, {92, 13, 12}, {94,  0,  0},
};

static const shell_ring_t pear_shell[] = {
    { 4,  0,  0}, { 5, 18, 16}, { 8, 26, 22}, {13, 33, 26}, {19, 39, 30},
    {27, 40, 31}, {36, 39, 31}, {47, 36, 29}, {58, 32, 27}, {67, 28, 24},
    {75, 25, 22}, {82, 22, 19}, {88, 16, 14}, {92, 10,  8}, {94,  0,  0},
};

static const shell_ring_t *const shells[] = {classic_shell, round_shell, pear_shell};
static const shell_ring_t robot_shells[][SHELL_RINGS] = {
    {
        {4, 0, 0}, {7, 24, 19}, {14, 33, 25}, {18, 34, 26}, {20, 34, 26},
        {24, 35, 27}, {38, 35, 27}, {41, 35, 27}, {62, 35, 27}, {78, 35, 27},
        {83, 35, 27}, {85, 34, 26}, {91, 29, 23}, {94, 21, 16}, {95, 0, 0},
    },
    {
        {4, 0, 0}, {7, 23, 20}, {14, 31, 27}, {18, 34, 29}, {20, 35, 30},
        {24, 37, 32}, {38, 40, 33}, {41, 40, 33}, {62, 40, 33}, {78, 38, 32},
        {83, 36, 30}, {85, 34, 28}, {91, 27, 23}, {94, 17, 15}, {95, 0, 0},
    },
    {
        {4, 0, 0}, {7, 26, 22}, {14, 37, 29}, {18, 39, 31}, {20, 39, 31},
        {24, 40, 32}, {38, 39, 31}, {41, 38, 31}, {62, 35, 28}, {78, 33, 26},
        {83, 32, 25}, {85, 31, 24}, {91, 26, 21}, {94, 20, 15}, {95, 0, 0},
    },
};
static const struct { float width, height; } eyes[] = {{1, 1}, {0.84f, 1.40f}, {1.26f, 0.78f}};
static const struct { float width, slope; } mouths[] = {{1, 0}, {0.72f, 0}, {1.15f, 1.65f}};
static const struct { float width, flare; } arms[] = {{4.9f, 1.7f}, {3.8f, 0.8f}, {6.4f, 2.1f}};
static const vec3_t palms[] = {{7.5f, 9, 7}, {9, 11, 7}, {8.7f, 7.4f, 7}};
static const vec3_t thumbs[] = {{4, 4.5f, 5}, {4, 5.4f, 5}, {4, 3.4f, 5}};
static const vec3_t soles[] = {{12, 5.5f, 15}, {15, 5.5f, 16}, {10.8f, 5.5f, 19}};

static const shell_ring_t *shell_rings;
static blob_appearance_t rendered_appearance;

static const vec3_t color_shifts[BLOB_COLOR_COUNT] = {
    [BLOB_MINT] = {0.17f, 0.29f, -0.42f},
    [BLOB_LILAC] = {0.86f, -0.25f, 0.02f},
    [BLOB_PEACH] = {1.29f, 0.04f, -0.54f},
};

// The animation meshes stay below 256 model depth units at the raster's 128× depth scale.
static uint16_t depth_buffer[BLOB_WIDTH * BLOB_HEIGHT];
_Static_assert(BLOB_WIDTH * BLOB_HEIGHT <= UINT16_MAX, "Face pixel index must fit in 16 bits");
static const uint32_t face_inks[BLOB_COLOR_COUNT + 1] = {0x07242F, 0x104B5F, 0x114E37, 0x603178, 0x773423};
static const uint32_t face_lights[BLOB_COLOR_COUNT + 1] = {0xB9F9FF, 0x80EFFF, 0xA1FFBC, 0xEAC0FF, 0xFFD094};
static uint16_t face_ink;
static struct {
    uint16_t under[FACE_PIXELS];
    uint16_t index[FACE_PIXELS];
    unsigned count;
} face_pixels;
// Each mesh finishes with the two rings before the renderer starts another.
static vertex_t rings[2][SIDES];
static uint16_t *frame;
static uint8_t *frame_alpha;
static int frame_width;
static int frame_left;
static float yaw_cos, yaw_sin, bank_cos, bank_sin;
static float body_height_scale, sprite_scale;
static blob_color_t color;
static bool metal, visor_face;
static int foot_x, foot_y;
static float circle_x[SIDES], circle_z[SIDES];
static float latitude_y[LATITUDES + 1], latitude_radius[LATITUDES + 1];
static bool geometry_ready;

static void select_skin(blob_part_t part)
{
    const unsigned tint = rendered_appearance.tint[part];
    color = tint ? tint - 1 : rendered_appearance.choice[BLOB_PART_COLOR];
    metal = (rendered_appearance.metal_parts & (1u << part)) != 0;
}

static vertex_t project(vec3_t point, vec3_t normal, material_t material)
{
    const float lowered_y = point.y * body_height_scale;
    const float x = point.x * yaw_cos + point.z * yaw_sin;
    const float z = point.z * yaw_cos - point.x * yaw_sin;
    const float y = lowered_y - 42.0f;
    const float nx = normal.x * yaw_cos + normal.z * yaw_sin;
    const float nz = normal.z * yaw_cos - normal.x * yaw_sin;
    const float ny = normal.y;
    const float light = render_max(0.0f, -0.39f * nx + 0.64f * ny + 0.66f * nz);
    const float gloss = render_max(0.0f, -0.22f * nx + 0.42f * ny + 0.88f * nz);
    const float gloss4 = gloss * gloss * gloss * gloss;
    const float highlight = gloss4 * gloss4;
    const float rim = 1.0f - fabsf(nz);

    vertex_t result = {
        .x = BLOB_WIDTH / 2 + x * bank_cos - y * bank_sin + foot_x,
        .y = BLOB_FEET_Y - 42.0f - (y * bank_cos + x * bank_sin) + 0.11f * z + foot_y,
        .depth = 96.0f + z + 0.11f * lowered_y,
        .alpha = 255.0f,
    };
    if (sprite_scale != 1.0f) {
        result.x = BLOB_WIDTH / 2 + (result.x - BLOB_WIDTH / 2) * sprite_scale;
        result.y = BLOB_FEET_Y + (result.y - BLOB_FEET_Y) * sprite_scale;
    }

    if (material == FACE) {
        return result;
    }
    if (metal) {
        if (material == JOINT || material == VISOR) {
            const float shine = 14.0f * light + 15.0f * highlight;
            result.red = 10.0f + shine;
            result.green = 20.0f + shine;
            result.blue = 30.0f + 1.3f * shine;
            return result;
        }
        const float reflected = render_max(0.0f, 1.0f - 2.5f * fabsf(ny - 0.44f));
        const float shine = 82.0f * reflected + 49.0f * highlight + 35.0f * rim + 45.0f * light;
        result.red = 65.0f + shine;
        result.green = 79.0f + shine;
        result.blue = 93.0f + shine;
    } else if (material == SHELL) {
        const float pearl = render_min(1.0f, point.y / 65.0f);
        const float glint = 98.0f * highlight + 25.0f * rim * rim * render_max(ny, 0.0f);
        result.red = 30.0f + 101.0f * pearl + 40.0f * light + glint;
        result.green = 119.0f + 65.0f * pearl + 31.0f * light + glint * 0.47f;
        result.blue = 151.0f + 56.0f * pearl + 28.0f * light + glint * 0.33f;
        const float frosting = render_min(1.0f, point.y / 50.0f);
        result.alpha = render_min(255.0f, 128.0f + 127.0f * frosting + 48.0f * rim);
    } else if (material == CHASSIS) {
        result.red = 30.0f + 31.0f * light;
        result.green = 92.0f + 57.0f * light;
        result.blue = 112.0f + 64.0f * light;
    } else {
        result.red = 29.0f + 50.0f * light + 136.0f * highlight;
        result.green = 122.0f + 68.0f * light + 51.0f * highlight + 13.0f * rim;
        result.blue = 151.0f + 59.0f * light + 34.0f * highlight + 11.0f * rim;
    }
    if (color != BLOB_AQUA) {
        const vec3_t shift = color_shifts[color];
        const float saturation = render_max(0.0f, result.blue - result.red);
        result.red += shift.x * saturation;
        result.green += shift.y * saturation;
        result.blue += shift.z * saturation;
    }
    return result;
}

static void triangle(const vertex_t *a, const vertex_t *b, const vertex_t *c, mesh_t mesh)
{
    const float abx = b->x - a->x;
    const float aby = b->y - a->y;
    const float acx = c->x - a->x;
    const float acy = c->y - a->y;
    const float area = abx * acy - aby * acx;
    if (((mesh == SOLID_MESH || mesh == SHELL_MESH) && area > 0.0f) || fabsf(area) < 0.01f) {
        return;
    }

    const int left = (int)render_max(frame_left, render_min(a->x, render_min(b->x, c->x)));
    const int right = (int)render_min(frame_left + frame_width - 1, render_max(a->x, render_max(b->x, c->x)));
    const int top = (int)render_max(0.0f, render_min(a->y, render_min(b->y, c->y)));
    const int bottom = (int)render_min(BLOB_HEIGHT - 1, render_max(a->y, render_max(b->y, c->y)));
    const float inverse = 1.0f / area;
    const float first_dx = left + 0.5f - a->x;
    const float dv = acy * inverse;
    const float dw = -aby * inverse;

    for (int y = top; y <= bottom; y++) {
        const float dy = y + 0.5f - a->y;
        float v = (first_dx * acy - dy * acx) * inverse;
        float w = (abx * dy - aby * first_dx) * inverse;
        const int row_start = y * frame_width - frame_left;
        for (int x = left; x <= right; x++, v += dv, w += dw) {
            const float u = 1.0f - v - w;
            // Roundoff near a shared edge can otherwise leave a crack between triangles.
            const float edge_epsilon = -0.00001f;
            if (u < edge_epsilon || v < edge_epsilon || w < edge_epsilon) {
                continue;
            }
            const int i = row_start + x;
            const uint16_t depth = (uint16_t)(128.0f * (u * a->depth + v * b->depth + w * c->depth));
            if (depth <= depth_buffer[i]) {
                continue;
            }
            if (mesh == FACE_MESH) {
                // Projected depths fit in 15 bits. Mark recorded pixels so mixed inks restore only once.
                if (depth_buffer[i] && face_pixels.count < FACE_PIXELS) {
                    const unsigned slot = face_pixels.count++;
                    face_pixels.index[slot] = i;
                    face_pixels.under[slot] = frame[i];
                    frame[i] = face_ink;
                    depth_buffer[i] |= FACE_MARK;
                }
                continue;
            }
            depth_buffer[i] = depth;
            uint32_t r = (uint32_t)render_min(255.0f, u * a->red + v * b->red + w * c->red);
            uint32_t g = (uint32_t)render_min(255.0f, u * a->green + v * b->green + w * c->green);
            uint32_t blue = (uint32_t)render_min(255.0f, u * a->blue + v * b->blue + w * c->blue);
            uint32_t alpha = 255;
            if (mesh == SHELL_MESH) {
                alpha = (uint32_t)render_min(255.0f, u * a->alpha + v * b->alpha + w * c->alpha);
                if (alpha < 255 && frame_alpha[i] == 255) {
                    const uint16_t under = frame[i];
                    const uint32_t rest = 255 - alpha;
                    const uint32_t red5 = under >> 11, green6 = (under >> 5) & 63, blue5 = under & 31;
                    r = (r * alpha + ((red5 << 3) | (red5 >> 2)) * rest) / 255;
                    g = (g * alpha + ((green6 << 2) | (green6 >> 4)) * rest) / 255;
                    blue = (blue * alpha + ((blue5 << 3) | (blue5 >> 2)) * rest) / 255;
                    alpha = 255;
                }
            }
            frame[i] = sprite_rgb565(r, g, blue);
            frame_alpha[i] = alpha;
        }
    }
}

static void join_rings(const vertex_t first[SIDES], const vertex_t second[SIDES], mesh_t mesh)
{
    for (int i = 0; i < SIDES; i++) {
        const int next = (i + 1) % SIDES;
        triangle(&first[i], &second[i], &second[next], mesh);
        triangle(&first[i], &second[next], &first[next], mesh);
    }
}

static void oval_profile(vec3_t center, vec3_t radius, const vec3_t *sole, material_t material)
{
    for (int row = 0; row <= LATITUDES; row++) {
        const vec3_t profile = sole && row <= LATITUDES / 2 ? *sole : radius;
        const bool seam = (material == BOOT && row < 4) || (material == GRIP && row == 6);
        const material_t finish = seam ? JOINT : material;
        vertex_t *ring = rings[row % 2];
        for (int i = 0; i < SIDES; i++) {
            const vec3_t normal = {
                circle_x[i] * latitude_radius[row],
                latitude_y[row],
                circle_z[i] * latitude_radius[row],
            };
            ring[i] = project((vec3_t) {
                center.x + profile.x * normal.x,
                center.y + profile.y * normal.y,
                center.z + profile.z * normal.z,
            }, normal, finish);
        }
        if (row) {
            join_rings(rings[(row - 1) % 2], ring, SOLID_MESH);
        }
    }
}

static void oval(vec3_t center, vec3_t radius, material_t material)
{
    oval_profile(center, radius, NULL, material);
}

static void shell(void)
{
    for (int row = 0; row < SHELL_RINGS; row++) {
        const shell_ring_t shape = shell_rings[row];
        const shell_ring_t below = shell_rings[row > 0 ? row - 1 : row];
        const shell_ring_t above = shell_rings[row + 1 < SHELL_RINGS ? row + 1 : row];
        const float slope = (above.width - below.width) / (above.y - below.y);
        const float normalize = 1.0f / sqrtf(1.0f + slope * slope);
        vertex_t *ring = rings[row % 2];
        for (int i = 0; i < SIDES; i++) {
            const float z = circle_z[i];
            const float flat_z = metal ? render_max(-1.0f, render_min(1.0f, z / 0.91f)) : z;
            material_t finish = SHELL;
            if (metal && row >= 7 && row <= 10 && z >= 0.50f) {
                finish = VISOR;
            } else if (metal && (row == 3 || row == 4)) {
                finish = JOINT;
            }
            ring[i] = project((vec3_t){shape.width * circle_x[i], shape.y, shape.depth * flat_z},
                              (vec3_t){circle_x[i] * normalize, -slope * normalize,
                                       z * normalize}, finish);
        }
        if (row) {
            join_rings(rings[(row - 1) % 2], ring, SHELL_MESH);
        }
    }
}

static vertex_t face_point(float x, float y)
{
    int row = 1;
    while (shell_rings[row].y < y) {
        row++;
    }
    const shell_ring_t lower = shell_rings[row - 1];
    const shell_ring_t upper = shell_rings[row];
    const float t = (y - lower.y) / (upper.y - lower.y);
    const float depth = lower.depth + (upper.depth - lower.depth) * t;
    const float width = lower.width + (upper.width - lower.width) * t;
    const float horizontal = x / width;
    const float curve = sqrtf(1.0f - horizontal * horizontal);
    const float z = depth * (visor_face ? render_min(1.0f, curve / 0.91f) : curve);
    return project((vec3_t){x, y, z + 0.7f}, (vec3_t){0, 0, 1}, FACE);
}

static void face_oval(float x, float y, float width, float height)
{
    const vertex_t center = face_point(x, y);
    vertex_t last = face_point(x + width, y);
    for (int i = 1; i <= SIDES; i++) {
        const int slot = i % SIDES;
        const vertex_t next = face_point(x + width * circle_x[slot], y + height * circle_z[slot]);
        triangle(&center, &last, &next, FACE_MESH);
        last = next;
    }
}

static void face_arc(float x, float y, float width, float rise, float slope)
{
    vertex_t previous_top = face_point(x - width, y + rise - slope + 0.75f);
    vertex_t previous_bottom = face_point(x - width, y + rise - slope - 0.75f);
    for (int i = 1; i <= 8; i++) {
        const float t = i * 0.25f - 1.0f;
        const float center = y + rise * t * t + slope * t;
        const float thickness = 1.1f - 0.35f * t * t;
        const vertex_t top = face_point(x + width * t, center + thickness);
        const vertex_t bottom = face_point(x + width * t, center - thickness);
        triangle(&previous_top, &previous_bottom, &top, FACE_MESH);
        triangle(&previous_bottom, &bottom, &top, FACE_MESH);
        previous_top = top;
        previous_bottom = bottom;
    }
}

static void extend_face_bounds(blob_face_bounds_t *bounds)
{
    for (unsigned i = 0; i < face_pixels.count; i++) {
        const int x = face_pixels.index[i] % frame_width;
        const int y = face_pixels.index[i] / frame_width;
        if (x < bounds->x1) bounds->x1 = x;
        if (x > bounds->x2) bounds->x2 = x;
        if (y < bounds->y1) bounds->y1 = y;
        if (y > bounds->y2) bounds->y2 = y;
    }
}

void blob_face_render(blob_face_t face, blob_face_bounds_t *bounds)
{
    if (bounds) {
        *bounds = (blob_face_bounds_t){.x1 = frame_width, .y1 = BLOB_HEIGHT, .x2 = -1, .y2 = -1};
        extend_face_bounds(bounds);
    }
    while (face_pixels.count) {
        const unsigned slot = --face_pixels.count;
        const unsigned pixel = face_pixels.index[slot];
        frame[pixel] = face_pixels.under[slot];
        depth_buffer[pixel] &= ~FACE_MARK;
    }
    const float look = face.look;
    const unsigned eye_style = rendered_appearance.choice[BLOB_PART_EYES];
    const unsigned mouth_style = rendered_appearance.choice[BLOB_PART_MOUTH];
    const float eye_width = eyes[eye_style].width;
    const float mouth_width = mouths[mouth_style].width;
    const float mouth_slope = mouths[mouth_style].slope;
    float left_height = 6.4f, right_height = 5.7f;
    float left_y = 68.0f, right_y = 66.0f;
    float brow = 0, brow_tilt = 0;
    switch (face.expression) {
    case BLOB_SMILING:
        left_height = 4.4f;
        right_height = 4.0f;
        break;
    case BLOB_CURIOUS:
        left_y += 2.0f;
        right_height = 3.6f;
        break;
    case BLOB_ALERT:
        left_height = 7.0f;
        right_height = 6.5f;
        break;
    case BLOB_SLEEPY:
        left_height = 2.8f;
        right_height = 2.4f;
        left_y -= 2.0f;
        right_y -= 2.0f;
        break;
    case BLOB_SAD:
        left_height = 4.1f;
        right_height = 3.8f;
        left_y -= 3.0f;
        right_y -= 3.0f;
        brow = 9.0f;
        brow_tilt = 2.4f;
        break;
    case BLOB_LOW:
        left_height = 2.8f;
        right_height = 2.6f;
        left_y -= 4.0f;
        right_y -= 4.0f;
        brow = 7.5f;
        brow_tilt = 0.8f;
        break;
    case BLOB_ANGRY:
        left_height = 3.8f;
        right_height = 3.8f;
        brow = 8.0f;
        brow_tilt = -3.5f;
        break;
    case BLOB_DISGUSTED:
        left_height = 3.0f;
        right_height = 4.5f;
        left_y += 2.0f;
        brow = 9.0f;
        brow_tilt = -1.5f;
        break;
    case BLOB_ANXIOUS:
        left_height = 7.4f;
        right_height = 7.0f;
        brow = 12.0f;
        brow_tilt = 1.6f;
        break;
    case BLOB_EXCITED:
        left_height = 7.8f;
        right_height = 7.1f;
        left_y += 1.0f;
        right_y += 1.0f;
        break;
    default:
        break;
    }
    const uint32_t *inks = visor_face ? face_lights : face_inks;
    const uint32_t eye_color = inks[rendered_appearance.tint[BLOB_PART_EYES]];
    face_ink = sprite_rgb565(eye_color >> 16, eye_color >> 8, eye_color);
    if (face.blink >= 7) {
        const float curve = face.expression == BLOB_SMILING || face.expression == BLOB_SLEEPY ? -1.5f : 0.9f;
        face_arc(-13.0f + look, left_y, 4.5f * eye_width, curve, 0);
        face_arc(13.0f + look, right_y, 4.2f * eye_width, curve, 0);
    } else {
        const float openness = (8 - face.blink) / 8.0f * eyes[eye_style].height;
        face_oval(-13.0f + look, left_y, 5.0f * eye_width, left_height * openness);
        face_oval(13.0f + look, right_y, 4.6f * eye_width, right_height * openness);
    }
    if (brow) {
        face_arc(-13.0f, left_y + brow, 5.3f, -1.1f, brow_tilt);
        face_arc(13.0f, right_y + brow, 5.0f, -1.1f, -brow_tilt);
    }
    const uint32_t mouth_color = inks[rendered_appearance.tint[BLOB_PART_MOUTH]];
    face_ink = sprite_rgb565(mouth_color >> 16, mouth_color >> 8, mouth_color);
    if (face.mouth) {
        face_oval(0, 47.0f, (face.expression == BLOB_SLEEPY ? 6.4f : 4.5f) * mouth_width, face.mouth);
    } else if (face.expression == BLOB_SMILING) {
        face_arc(0, 46.0f, 8.0f * mouth_width, 3.6f, mouth_slope);
    } else if (face.expression == BLOB_SLEEPY) {
        face_arc(0, 46.0f, 5.6f * mouth_width, 1.4f, mouth_slope);
    } else if (face.expression == BLOB_LOW) {
        face_arc(0, 46.0f, 5.3f * mouth_width, -0.8f, mouth_slope);
    } else if (face.expression == BLOB_EXCITED) {
        face_arc(0, 45.0f, 9.0f * mouth_width, 4.2f, mouth_slope);
        face_oval(0, 46.5f, 6.0f * mouth_width, 3.5f);
    } else if (face.expression == BLOB_SAD || face.expression == BLOB_ANGRY) {
        const bool angry = face.expression == BLOB_ANGRY;
        face_arc(0, 48.0f, (angry ? 8.3f : 6.7f) * mouth_width, angry ? -1.7f : -4.4f, mouth_slope);
    } else if (face.expression == BLOB_DISGUSTED) {
        face_arc(1.0f, 47.0f, 6.8f * mouth_width, -1.4f, 2.2f + mouth_slope);
    } else if (face.expression == BLOB_ANXIOUS) {
        face_arc(0, 47.5f, 4.7f * mouth_width, -2.7f, mouth_slope);
    } else if (face.expression == BLOB_CURIOUS || face.expression == BLOB_ALERT) {
        face_oval(look * 0.5f, 47.5f, 2.8f * mouth_width, 2.0f);
    } else if (mouth_style) {
        face_arc(0, 46.0f, 5.6f * mouth_width, 1.4f, mouth_slope);
    }
    if (bounds) {
        extend_face_bounds(bounds);
    }
}

static vec3_t scoop_target(int scoop)
{
    const float lift = render_max(0, scoop - BLOB_SCOOP_STEPS) / BLOB_SCOOP_STEPS;
    return (vec3_t){16.0f, 10.0f + 28.0f * lift, 42.0f};
}

void blob_scoop_center(int scoop, int *x, int *y)
{
    vec3_t target = scoop_target(scoop);
    target.x = 0;
    target.y += 5.0f;
    const vertex_t held = project(target, (vec3_t){0, 0, 1}, FACE);
    *x = (int)(held.x - BLOB_WIDTH / 2);
    *y = (int)(held.y - BLOB_FEET_Y);
}

static void arm(int side, float swing, float reach, float wave, float sway, int scoop)
{
    select_skin(BLOB_PART_ARMS);
    const unsigned arm_style = rendered_appearance.choice[BLOB_PART_ARMS];
    float extension = -1.0f + 28.0f * reach + 14.0f * wave + sway;
    float hang = 35.0f - 27.0f * reach - 46.0f * wave;
    float forward = 29.0f + 12.0f * reach + 1.2f * swing;
    const float lift = 0.35f * fabsf(swing);
    if (scoop) {
        const vec3_t target = scoop_target(scoop);
        const float grip = render_min(scoop, BLOB_SCOOP_STEPS) / BLOB_SCOOP_STEPS;
        extension += (target.x - 36.0f - extension) * grip;
        hang += (54.0f + lift - target.y - hang) * grip;
        forward += (target.z + 8.0f - forward) * grip;
    }
    vec3_t center = {0};
    const float shoulder = metal ? 6.0f : 0.0f;
    for (int row = 0; row < ARM_RINGS; row++) {
        const float t = (float)row / (ARM_RINGS - 1);
        center = (vec3_t) {
            side * (29.0f + 7.0f * t + extension * t * t + shoulder * (1.0f - t * t)),
            54.0f - hang * t + lift * t * t,
            -8.0f + forward * t * t,
        };
        const float tangent_x = 7.0f + 2.0f * (extension - shoulder) * t;
        const float tangent_y = -hang + 2.0f * lift * t;
        const float length = sqrtf(tangent_x * tangent_x + tangent_y * tangent_y);
        const bool joint = metal && (row == 4 || row == 5 || row == ARM_RINGS - 1);
        const float width = (arms[arm_style].width + arms[arm_style].flare * t) *
                            (metal ? (joint ? 0.67f : 1.3f) : 1.0f);
        vertex_t *ring = rings[row % 2];
        for (int i = 0; i < SIDES; i++) {
            const vec3_t normal = {
                -side * tangent_y * circle_x[i] / length,
                tangent_x * circle_x[i] / length,
                circle_z[i],
            };
            ring[i] = project((vec3_t) {
                center.x + width * normal.x,
                center.y + width * normal.y,
                center.z + width * normal.z,
            }, normal, joint ? JOINT : GEL);
        }
        if (row) {
            join_rings(rings[(row - 1) % 2], ring, OPEN_MESH);
        }
    }
    const unsigned hand_style = rendered_appearance.choice[BLOB_PART_HANDS];
    const vec3_t palm = palms[hand_style];
    select_skin(BLOB_PART_HANDS);
    // Expand the palm outward so the inner grip surface stays aligned with the dew.
    oval((vec3_t){center.x + side * (palm.x - palms[0].x), center.y, center.z}, palm, metal ? GRIP : GEL);
    oval((vec3_t){center.x - side * 5.0f, center.y + 4.0f, center.z + 3.0f},
         thumbs[hand_style], GEL);
}

void blob_model_render_scaled(uint16_t *pixels, int width, blob_pose_t pose, blob_face_t face,
                              const blob_appearance_t *appearance, unsigned scale)
{
    if (!geometry_ready) {
        for (int i = 0; i < SIDES; i++) {
            const float angle = i * (6.2831853f / SIDES);
            circle_x[i] = cosf(angle);
            circle_z[i] = sinf(angle);
        }
        for (int row = 0; row <= LATITUDES; row++) {
            const float angle = row * (3.1415927f / LATITUDES) - 1.5707963f;
            latitude_y[row] = sinf(angle);
            latitude_radius[row] = cosf(angle);
        }
        geometry_ready = true;
    }
    frame = pixels;
    frame_width = width;
    frame_left = (BLOB_WIDTH - width) / 2;
    const size_t count = width * BLOB_HEIGHT;
    frame_alpha = sprite_alpha(pixels, count);
    sprite_scale = scale / (float)BLOB_SCALE_ONE;
    face_pixels.count = 0;
    for (unsigned i = 0; i < BLOB_PART_COUNT; i++) {
        const unsigned option = appearance->choice[i];
        rendered_appearance.choice[i] = option < blob_parts[i].count ? option : 0;
    }
    for (unsigned i = 0; i < BLOB_PART_COLOR; i++) {
        const unsigned option = appearance->tint[i];
        rendered_appearance.tint[i] = option <= BLOB_COLOR_COUNT ? option : 0;
    }
    rendered_appearance.metal_parts = appearance->metal_parts;
    visor_face = (appearance->metal_parts & (1u << BLOB_PART_BODY)) != 0;
    const unsigned body_style = rendered_appearance.choice[BLOB_PART_BODY];
    shell_rings = visor_face ? robot_shells[body_style] : shells[body_style];
    memset(pixels, 0, count * 3);
    memset(depth_buffer, 0, count * sizeof(*depth_buffer));
    yaw_cos = cosf(pose.yaw * 0.0174533f);
    yaw_sin = sinf(pose.yaw * 0.0174533f);
    const float roll = pose.bank * 0.0174533f;
    const float progress = pose.sit / (float)BLOB_SIT_MAX;
    const float sit = progress * progress * (3.0f - 2.0f * progress);
    const float stance = 19.0f + 2.0f * sit;

    bank_cos = 1.0f;
    bank_sin = 0.0f;
    body_height_scale = 1.0f;
    const unsigned foot_style = rendered_appearance.choice[BLOB_PART_FEET];
    vec3_t foot = soles[foot_style];
    foot.z += 2.0f * sit;
    const vec3_t sole = {soles[0].x, soles[0].y, soles[0].z + 2.0f * sit};
    select_skin(BLOB_PART_FEET);
    for (int i = 0; i < 2; i++) {
        foot_x = pose.feet[i].x;
        foot_y = pose.feet[i].y - pose.feet[i].lift;
        oval_profile((vec3_t){i ? stance : -stance, 8, 11.0f + 9.0f * sit},
                     foot, foot_style ? &sole : NULL, metal ? BOOT : GEL);
    }
    foot_x = 0;
    foot_y = 0;
    bank_cos = cosf(roll);
    bank_sin = sinf(roll);
    body_height_scale = 1.0f - (BLOB_SIT_DROP * sit + (visor_face ? 0 : pose.squash)) / 94.0f;
    select_skin(BLOB_PART_BODY);
    oval((vec3_t){0, 15, -3}, (vec3_t){26, 6, 21}, CHASSIS);
    arm(-1, pose.arm_swing, pose.reach / 12.0f, 0, 0, pose.scoop);
    arm(1, -pose.arm_swing, pose.reach / 12.0f, pose.wave / 12.0f, pose.wave_sway, pose.scoop);
    select_skin(BLOB_PART_BODY);
    shell();
    blob_face_render(face, NULL);
}

void blob_model_render(uint16_t *pixels, blob_pose_t pose, blob_face_t face,
                       const blob_appearance_t *appearance)
{
    blob_model_render_scaled(pixels, BLOB_WIDTH, pose, face, appearance, BLOB_SCALE_ONE);
}
