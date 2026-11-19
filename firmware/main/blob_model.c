#include "blob_model.h"
#include "render_math.h"

#include <math.h>
#include <stdbool.h>
#include <string.h>

enum { SIDES = 24, LATITUDES = 10, ARM_RINGS = 9 };

typedef enum { GEL, SHELL, CHASSIS, FACE } material_t;
typedef enum { OPEN_MESH, SOLID_MESH, SHELL_MESH } mesh_t;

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

static const shell_ring_t shell_rings[] = {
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

enum { SHELL_RINGS = sizeof(shell_rings) / sizeof(shell_rings[0]) };

static const vec3_t color_shifts[BLOB_COLOR_COUNT] = {
    [BLOB_MINT] = {0.17f, 0.29f, -0.42f},
    [BLOB_LILAC] = {0.86f, -0.25f, 0.02f},
    [BLOB_PEACH] = {1.29f, 0.04f, -0.54f},
};

static uint16_t depth_buffer[BLOB_WIDTH * BLOB_HEIGHT];
// Each mesh finishes with the two rings before the renderer starts another.
static vertex_t rings[2][SIDES];
static uint32_t *frame;
static float yaw_cos, yaw_sin, bank_cos, bank_sin;
static float body_height_scale;
static blob_color_t color;
static int foot_x, foot_y;
static float circle_x[SIDES], circle_z[SIDES];
static float latitude_y[LATITUDES + 1], latitude_radius[LATITUDES + 1];
static bool geometry_ready;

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

    if (material == SHELL) {
        const float pearl = render_min(1.0f, point.y / 65.0f);
        const float glint = 98.0f * highlight + 25.0f * rim * rim * render_max(ny, 0.0f);
        result.red = 30.0f + 101.0f * pearl + 40.0f * light + glint;
        result.green = 119.0f + 65.0f * pearl + 31.0f * light + glint * 0.47f;
        result.blue = 151.0f + 56.0f * pearl + 28.0f * light + glint * 0.33f;
        const float frosting = render_min(1.0f, point.y / 50.0f);
        result.alpha = render_min(255.0f, 128.0f + 127.0f * frosting + 48.0f * rim);
    } else if (material == FACE) {
        result.red = 7;
        result.green = 36;
        result.blue = 47;
    } else if (material == CHASSIS) {
        result.red = 30.0f + 31.0f * light;
        result.green = 92.0f + 57.0f * light;
        result.blue = 112.0f + 64.0f * light;
    } else {
        result.red = 29.0f + 50.0f * light + 136.0f * highlight;
        result.green = 122.0f + 68.0f * light + 51.0f * highlight + 13.0f * rim;
        result.blue = 151.0f + 59.0f * light + 34.0f * highlight + 11.0f * rim;
    }
    if (material != FACE && color != BLOB_AQUA) {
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
    if ((mesh != OPEN_MESH && area > 0.0f) || fabsf(area) < 0.01f) {
        return;
    }

    const int left = (int)render_max(0.0f, render_min(a->x, render_min(b->x, c->x)));
    const int right = (int)render_min(BLOB_WIDTH - 1, render_max(a->x, render_max(b->x, c->x)));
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
        const int row_start = y * BLOB_WIDTH;
        for (int x = left; x <= right; x++, v += dv, w += dw) {
            const float u = 1.0f - v - w;
            if (u < 0.0f || v < 0.0f || w < 0.0f) {
                continue;
            }
            const int i = row_start + x;
            const uint16_t depth = (uint16_t)(128.0f * (u * a->depth + v * b->depth + w * c->depth));
            if (depth <= depth_buffer[i]) {
                continue;
            }
            depth_buffer[i] = depth;
            uint32_t r = (uint32_t)render_min(255.0f, u * a->red + v * b->red + w * c->red);
            uint32_t g = (uint32_t)render_min(255.0f, u * a->green + v * b->green + w * c->green);
            uint32_t blue = (uint32_t)render_min(255.0f, u * a->blue + v * b->blue + w * c->blue);
            uint32_t alpha = 255;
            if (mesh == SHELL_MESH) {
                alpha = (uint32_t)render_min(255.0f, u * a->alpha + v * b->alpha + w * c->alpha);
                const uint32_t under = frame[i];
                if (alpha < 255 && (under >> 24) == 255) {
                    const uint32_t rest = 255 - alpha;
                    r = (r * alpha + ((under >> 16) & 255) * rest) / 255;
                    g = (g * alpha + ((under >> 8) & 255) * rest) / 255;
                    blue = (blue * alpha + (under & 255) * rest) / 255;
                    alpha = 255;
                }
            }
            frame[i] = (alpha << 24) | (r << 16) | (g << 8) | blue;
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

static void oval(vec3_t center, vec3_t radius, material_t material)
{
    for (int row = 0; row <= LATITUDES; row++) {
        vertex_t *ring = rings[row % 2];
        for (int i = 0; i < SIDES; i++) {
            const vec3_t normal = {
                circle_x[i] * latitude_radius[row],
                latitude_y[row],
                circle_z[i] * latitude_radius[row],
            };
            ring[i] = project((vec3_t) {
                center.x + radius.x * normal.x,
                center.y + radius.y * normal.y,
                center.z + radius.z * normal.z,
            }, normal, material);
        }
        if (row) {
            join_rings(rings[(row - 1) % 2], ring, SOLID_MESH);
        }
    }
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
            ring[i] = project((vec3_t){shape.width * circle_x[i], shape.y, shape.depth * circle_z[i]},
                              (vec3_t){circle_x[i] * normalize, -slope * normalize,
                                       circle_z[i] * normalize}, SHELL);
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
    const float z = depth * sqrtf(1.0f - horizontal * horizontal);
    return project((vec3_t){x, y, z + 0.7f}, (vec3_t){0, 0, 1}, FACE);
}

static void face_oval(float x, float y, float width, float height)
{
    const vertex_t center = face_point(x, y);
    vertex_t last = face_point(x + width, y);
    for (int i = 1; i <= SIDES; i++) {
        const int slot = i % SIDES;
        const vertex_t next = face_point(x + width * circle_x[slot], y + height * circle_z[slot]);
        triangle(&center, &last, &next, OPEN_MESH);
        last = next;
    }
}

static void arm(int side, float swing, float reach, float wave)
{
    const float extension = -1.0f + 37.0f * reach;
    const float hang = 35.0f - 28.0f * reach - 32.0f * wave;
    const float forward = 29.0f - 4.0f * reach;
    vec3_t center = {0};
    for (int row = 0; row < ARM_RINGS; row++) {
        const float t = (float)row / (ARM_RINGS - 1);
        center = (vec3_t) {
            side * (29.0f + 7.0f * t + extension * t * t),
            54.0f - hang * t + swing * t * t,
            -8.0f + forward * t * t,
        };
        const float tangent_x = 7.0f + 2.0f * extension * t;
        const float tangent_y = -hang + 2.0f * swing * t;
        const float length = sqrtf(tangent_x * tangent_x + tangent_y * tangent_y);
        const float width = 4.9f + 1.7f * t;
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
            }, normal, GEL);
        }
        if (row) {
            join_rings(rings[(row - 1) % 2], ring, OPEN_MESH);
        }
    }
    oval(center, (vec3_t){7.5f, 9, 7}, GEL);
    oval((vec3_t){center.x - side * 5.0f, center.y + 4.0f, center.z + 3.0f},
         (vec3_t){4, 4.5f, 5}, GEL);
}

void blob_model_render(uint32_t *pixels, blob_pose_t pose)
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
    color = (unsigned)pose.color < BLOB_COLOR_COUNT ? pose.color : BLOB_AQUA;
    memset(pixels, 0, BLOB_WIDTH * BLOB_HEIGHT * sizeof(*pixels));
    memset(depth_buffer, 0, sizeof(depth_buffer));
    yaw_cos = cosf(pose.yaw * 0.0174533f);
    yaw_sin = sinf(pose.yaw * 0.0174533f);
    const float roll = pose.bank * 0.0174533f;
    bank_cos = cosf(roll);
    bank_sin = sinf(roll);
    const float progress = pose.sit / (float)BLOB_SIT_MAX;
    const float sit = progress * progress * (3.0f - 2.0f * progress);
    const float seated_scale = 1.0f - BLOB_SIT_DROP * sit / 94.0f;
    const float stance = 19.0f + 4.0f * sit;

    body_height_scale = 1.0f;
    for (int i = 0; i < 2; i++) {
        foot_x = pose.feet[i].x;
        foot_y = pose.feet[i].y - pose.feet[i].lift;
        oval((vec3_t){i ? stance : -stance, 8, 11.0f + 17.0f * sit},
             (vec3_t){12, 5.5f, 15.0f + 3.0f * sit}, GEL);
    }
    foot_x = 0;
    foot_y = 0;
    body_height_scale = seated_scale;
    oval((vec3_t){0, 15, -3}, (vec3_t){26, 6, 21}, CHASSIS);
    arm(-1, pose.arm_swing, pose.reach / 12.0f, 0);
    arm(1, -pose.arm_swing, render_max(pose.reach, pose.wave) / 12.0f, pose.wave / 12.0f);
    shell();
    face_oval(-13, 68, 5.0f, 6.4f);
    face_oval(13, 66, 4.6f, 5.7f);
    if (pose.bite) {
        face_oval(0, 47, 5.0f, pose.bite);
    }
}
