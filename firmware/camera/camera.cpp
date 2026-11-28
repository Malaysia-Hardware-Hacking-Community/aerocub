#include "pet_camera.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <utility>
#include "bsp/esp_mosaico.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "human_face_detect.hpp"
#include "mosaico_module_camera.h"

namespace {
constexpr unsigned side = 192;
constexpr unsigned image_bytes = side * side * sizeof(uint16_t);
const char *const tag = "pet_camera";
void (*report)(bool);
lv_obj_t *overlay, *image, *caption;
lv_image_dsc_t picture{};
const char *status = "Starting camera";

void show_frame(const uint16_t *pixels, const char *message)
{
    if (!bsp_display_lock(50)) return;
    status = message;
    if (overlay && !lv_obj_has_flag(overlay, LV_OBJ_FLAG_HIDDEN)) {
        lv_label_set_text_static(caption, status);
        if (pixels && picture.data) {
            memcpy(const_cast<uint8_t *>(picture.data), pixels, image_bytes);
            lv_obj_remove_flag(image, LV_OBJ_FLAG_HIDDEN);
            lv_obj_invalidate(image);
        } else {
            lv_obj_add_flag(image, LV_OBJ_FLAG_HIDDEN);
        }
    }
    bsp_display_unlock();
}

bool faces_camera(const dl::detect::result_t &face)
{
    if (face.keypoint.size() != 10) return false;
    // In an upright frontal face the eyes are the top pair, with the nose between them.
    std::array<std::pair<int, int>, 5> points;
    for (size_t i = 0; i < points.size(); ++i) {
        points[i] = {face.keypoint[2 * i + 1], face.keypoint[2 * i]};
    }
    std::sort(points.begin(), points.end());
    const int span = abs(points[0].second - points[1].second);
    const int nose_offset = abs(2 * points[2].second - points[0].second - points[1].second);
    return span >= 8 && (points[1].first - points[0].first) * 2 < span &&
           nose_offset * 2 <= span && points[2].first > points[1].first;
}

uint8_t clamp_channel(int value) { return std::clamp(value >> 8, 0, 255); }

bool convert(const mosaico_camera_frame_t &frame, uint16_t *pixels)
{
    const size_t stride = frame.bytes_per_line ? frame.bytes_per_line : size_t(frame.width) * 2;
    const unsigned crop = std::min(frame.width, frame.height) & ~1U;
    // DVP frames can arrive a few rows short; sample only the rows that were written.
    const unsigned rows = stride ? std::min<size_t>(frame.height, frame.size / stride) : 0;
    if (!frame.data || frame.pixel_format != V4L2_PIX_FMT_UYVY || crop < side ||
        stride < size_t(frame.width) * 2 || rows < frame.height / 2) {
        ESP_LOGW(tag, "Frame rejected: %ux%u fmt=0x%08lx stride=%u size=%u", unsigned(frame.width),
                 unsigned(frame.height), (unsigned long)frame.pixel_format, unsigned(stride), unsigned(frame.size));
        return false;
    }
    // Sample a centered, upright crop once for both LVGL and the face model.
    for (unsigned y = 0; y < side; ++y) {
        const unsigned sx = (frame.width - crop) / 2 + crop - 1 - y * crop / side;
        for (unsigned x = 0; x < side; ++x) {
            const unsigned sy = std::min<unsigned>((frame.height - crop) / 2 + x * crop / side, rows - 1);
            const uint8_t *pair = static_cast<const uint8_t *>(frame.data) + sy * stride + (sx & ~1U) * 2;
            const int luma = 298 * (int(pair[1 + 2 * (sx & 1U)]) - 16);
            const int u = int(pair[0]) - 128, v = int(pair[2]) - 128;
            const unsigned r = clamp_channel(luma + 409 * v + 128);
            const unsigned g = clamp_channel(luma - 100 * u - 208 * v + 128);
            const unsigned b = clamp_channel(luma + 516 * u + 128);
            pixels[y * side + x] = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
        }
    }
    return true;
}

void camera_worker(void *)
{
    mosaico_camera_config_t config = MOSAICO_CAMERA_DEFAULT_CONFIG();
    auto *pixels = static_cast<uint16_t *>(heap_caps_malloc(image_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!pixels) {
        show_frame(nullptr, "Camera memory unavailable");
        vTaskDelete(nullptr);
        return;
    }
    HumanFaceDetect detector(HumanFaceDetect::MSRMNP_S8_V1, false);
    dl::image::img_t input{.data = pixels, .width = side, .height = side, .pix_type = dl::image::DL_IMAGE_PIX_TYPE_RGB565LE};
    for (;;) {
        mosaico_camera_handle_t camera = nullptr;
        esp_err_t err = mosaico_camera_new(&config, &camera);
        if (err == ESP_OK) err = mosaico_camera_open(camera);
        // A software restart leaves the sensor silent until it is power cycled; PWDN sleep/wake resets it.
        if (err == ESP_OK) err = mosaico_camera_set_power_down(camera, true);
        if (err == ESP_OK) vTaskDelay(pdMS_TO_TICKS(100));
        if (err == ESP_OK) err = mosaico_camera_set_power_down(camera, false);
        if (err == ESP_OK) err = mosaico_camera_start_stream(camera);
        bool first = true;
        while (err == ESP_OK) {
            mosaico_camera_frame_t frame{};
            err = mosaico_camera_get_frame(camera, &frame);
            if (err != ESP_OK) break;
            const bool valid = convert(frame, pixels);
            err = mosaico_camera_return_frame(camera, &frame);
            if (err != ESP_OK) break;
            if (!valid) continue;
            if (first) ESP_LOGI(tag, "Live camera frames received");
            first = false;
            const auto &faces = detector.run(input);
            const bool facing = std::any_of(faces.begin(), faces.end(), faces_camera);
            report(facing);
            show_frame(pixels, facing ? "I see you!" : "Look toward the camera");
            vTaskDelay(pdMS_TO_TICKS(45));
        }
        if (camera) mosaico_camera_del(camera);
        report(false);
        show_frame(nullptr, "Camera unavailable");
        ESP_LOGW(tag, "Camera stopped (%s); retrying", esp_err_to_name(err));
        vTaskDelay(pdMS_TO_TICKS(2500));
    }
}

void toggle(lv_event_t *)
{
    const bool opening = lv_obj_has_flag(overlay, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_flag(overlay, LV_OBJ_FLAG_HIDDEN, !opening);
    if (opening) {
        lv_obj_move_foreground(overlay);
        lv_obj_add_flag(image, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text_static(caption, status);
    }
}
}

extern "C" void pet_camera_start(void (*report_face)(bool))
{
    report = report_face;
    if (xTaskCreate(camera_worker, "pet_camera", 8192, nullptr, 3, nullptr) != pdPASS)
        show_frame(nullptr, "Camera task unavailable");
}

extern "C" void pet_camera_bind_preview(lv_obj_t *screen, lv_obj_t *button)
{
    overlay = lv_obj_create(screen);
    lv_obj_set_size(overlay, 272, 310);
    lv_obj_center(overlay);
    lv_obj_remove_flag(overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(overlay, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(overlay, [](lv_event_t *) { overlay = nullptr; }, LV_EVENT_DELETE, nullptr);
    image = lv_image_create(overlay);
    if (!picture.data) {
        picture.header.magic = LV_IMAGE_HEADER_MAGIC;
        picture.header.cf = LV_COLOR_FORMAT_RGB565;
        picture.header.w = picture.header.h = side;
        picture.header.stride = side * 2;
        picture.data_size = image_bytes;
        picture.data = static_cast<const uint8_t *>(heap_caps_calloc(1, image_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    }
    if (picture.data) lv_image_set_src(image, &picture);
    lv_obj_align(image, LV_ALIGN_TOP_MID, 0, 2);
    caption = lv_label_create(overlay);
    lv_label_set_text_static(caption, status);
    lv_obj_align(caption, LV_ALIGN_TOP_MID, 0, 202);
    lv_obj_t *close = lv_button_create(overlay);
    lv_obj_align(close, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_label_set_text_static(lv_label_create(close), "Back to pet");
    lv_obj_add_event_cb(close, toggle, LV_EVENT_CLICKED, nullptr);
    lv_obj_add_event_cb(button, toggle, LV_EVENT_CLICKED, nullptr);
}
