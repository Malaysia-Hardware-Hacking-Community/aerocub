#include "enclosure.h"

#include "esp_heap_caps.h"
#include "esp_jpeg_dec.h"
#include "esp_log.h"

extern const uint8_t meadow_start[] asm("_binary_meadow_jpg_start");
extern const uint8_t meadow_end[] asm("_binary_meadow_jpg_end");
extern const uint8_t lagoon_start[] asm("_binary_lagoon_jpg_start");
extern const uint8_t lagoon_end[] asm("_binary_lagoon_jpg_end");
extern const uint8_t glasshouse_start[] asm("_binary_glasshouse_jpg_start");
extern const uint8_t glasshouse_end[] asm("_binary_glasshouse_jpg_end");

const enclosure_t enclosures[ENCLOSURE_COUNT] = {
    {
        .name = "Meadow", .landmark = "Daisies", .thought = "I could watch these all day.",
        .landmark_area = {376, 286, 479, 385}, .destination = {312, 329}, .spawn = {220, 308},
        .top = 199, .bottom = 373,
        .far_left = 88, .far_right = 392, .near_left = 125, .near_right = 355,
        .ground_shadow = 0x244824,
    },
    {
        .name = "Lagoon", .landmark = "Fountain", .thought = "I like the sound of water.",
        .landmark_area = {56, 110, 158, 185}, .destination = {166, 217}, .spawn = {261, 312},
        .top = 195, .bottom = 382,
        .far_left = 145, .far_right = 390, .near_left = 193, .near_right = 395,
        .ground_shadow = 0x42656F,
    },
    {
        .name = "Glasshouse", .landmark = "Orchids", .thought = "The orchids are so bright.",
        .landmark_area = {376, 107, 479, 188}, .destination = {315, 240}, .spawn = {238, 310},
        .top = 197, .bottom = 373,
        .far_left = 169, .far_right = 307, .near_left = 124, .near_right = 366,
        .ground_shadow = 0x69472B,
    },
};

static const struct {
    const uint8_t *start;
    const uint8_t *end;
} sources[ENCLOSURE_COUNT] = {
    {meadow_start, meadow_end},
    {lagoon_start, lagoon_end},
    {glasshouse_start, glasshouse_end},
};

lv_point_t enclosure_ground(const enclosure_t *enclosure, lv_point_t point)
{
    point.y = LV_CLAMP(enclosure->top, point.y, enclosure->bottom);
    const int depth = point.y - enclosure->top;
    const int span = enclosure->bottom - enclosure->top;
    const int left = enclosure->far_left +
                     (enclosure->near_left - enclosure->far_left) * depth / span;
    const int right = enclosure->far_right +
                      (enclosure->near_right - enclosure->far_right) * depth / span;
    point.x = LV_CLAMP(left, point.x, right);
    return point;
}

const lv_image_dsc_t *enclosure_image(unsigned index)
{
    static lv_image_dsc_t images[ENCLOSURE_COUNT];
    if (index >= ENCLOSURE_COUNT) {
        return NULL;
    }
    if (images[index].data) {
        return &images[index];
    }

    jpeg_dec_config_t config = DEFAULT_JPEG_DEC_CONFIG();
    config.output_type = JPEG_PIXEL_FORMAT_RGB565_LE;
    jpeg_dec_handle_t decoder;
    if (jpeg_dec_open(&config, &decoder) != JPEG_ERR_OK) {
        return NULL;
    }

    jpeg_dec_io_t io = {
        .inbuf = (uint8_t *)sources[index].start,
        .inbuf_len = (int)(sources[index].end - sources[index].start),
    };
    jpeg_dec_header_info_t info;
    const size_t size = ENCLOSURE_PIXELS * ENCLOSURE_PIXELS * 2;
    if (jpeg_dec_parse_header(decoder, &io, &info) == JPEG_ERR_OK &&
        info.width == ENCLOSURE_PIXELS && info.height == ENCLOSURE_PIXELS) {
        io.outbuf = heap_caps_aligned_alloc(16, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (io.outbuf && jpeg_dec_process(decoder, &io) != JPEG_ERR_OK) {
            heap_caps_free(io.outbuf);
            io.outbuf = NULL;
        }
    }
    jpeg_dec_close(decoder);
    if (!io.outbuf) {
        ESP_LOGE("aerocub", "Could not load %s", enclosures[index].name);
        return NULL;
    }

    images[index] = (lv_image_dsc_t) {
        .header = {
            .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565,
            .w = ENCLOSURE_PIXELS, .h = ENCLOSURE_PIXELS, .stride = ENCLOSURE_PIXELS * 2,
        },
        .data_size = size,
        .data = io.outbuf,
    };
    return &images[index];
}
