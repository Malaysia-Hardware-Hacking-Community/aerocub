#include "board_io.h"
#include "pet_sfx.h"

#include <inttypes.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "bsp/esp_mosaico.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#if AEROCUB_LOCAL_VOICE
#include "speech.h"
#endif

enum {
    AUDIO_FRAMES = BSP_AUDIO_DEFAULT_SAMPLE_RATE / 4,
    AUDIO_SAMPLES = AUDIO_FRAMES * BSP_AUDIO_DEFAULT_CHANNELS,
    VOICE_SAMPLE_RATE = 16000,
    VOICE_FRAMES = VOICE_SAMPLE_RATE / 50,
    VOICE_CAPTURE_SAMPLES = VOICE_FRAMES * BSP_AUDIO_DEFAULT_CHANNELS,
    VOICE_PACKET_BYTES = 3 + VOICE_FRAMES * 4,
    VOICE_MAX_PACKETS = 200,
    VOICE_LEASE_MS = 4000,
    VOICE_REPLY_MS = 5000,
    // The LLM reply may follow the topic reply; accept it for a few seconds after the bubble changes.
    VOICE_TEXT_MS = 8000,
    VOICE_SNAPSHOT_MAX = 112,
};

static const char *TAG = "aerocub_io";
static atomic_uint presses, pending_sfx;
static atomic_bool ai_held, audio_busy;
static atomic_uint relay_until, waiting_turn, reply_until;
static TaskHandle_t audio_task;
// Sound effects and the agent reply stream share one speaker codec handle.
static SemaphoreHandle_t speaker_lock;
static int voice_output;
static portMUX_TYPE snapshot_lock = portMUX_INITIALIZER_UNLOCKED;
static char snapshot[VOICE_SNAPSHOT_MAX];
static char voice_text[96];
static unsigned answered_turn;
static uint32_t answered_until;

#if AEROCUB_LOCAL_VOICE
static atomic_uint local_reply;

char board_voice_take_local_reply(void)
{
    return atomic_exchange(&local_reply, 0);
}
#endif

static bool before_deadline(uint32_t deadline)
{
    return (int32_t)(deadline - xTaskGetTickCount()) > 0;
}

void board_voice_set_snapshot(const char *text)
{
    taskENTER_CRITICAL(&snapshot_lock);
    strlcpy(snapshot, text, sizeof(snapshot));
    taskEXIT_CRITICAL(&snapshot_lock);
}

const char *board_voice_text(void)
{
    return voice_text;
}

static bool parse_turn(const char *hex, unsigned *turn)
{
    char digits[9];
    memcpy(digits, hex, 8);
    digits[8] = '\0';
    char *end;
    *turn = strtoul(digits, &end, 16);
    return end == digits + 8;
}

char board_voice_input(char byte)
{
    static char line[sizeof(voice_text) + 10];
    static size_t length;
    if (byte == '@') {
        length = 1;
    } else if (length && byte == '\n') {
        const size_t size = length;
        length = 0;
        if (size == 2 && line[1] == 'V') {
            const uint32_t previous = atomic_exchange(&relay_until, xTaskGetTickCount() + pdMS_TO_TICKS(VOICE_LEASE_MS));
#if CONFIG_AEROCUB_SIMULATOR
            if (!previous || !before_deadline(previous)) {
                ESP_LOGI(TAG, "voice: relay connected");
            }
#else
            (void)previous;
#endif
        } else if (size == 11 && line[1] == 'R' &&
                   line[10] && strchr("GMNHEPBLU", line[10])) {
            const char intent = line[10];
            unsigned turn;
            unsigned pending = atomic_load(&waiting_turn);
            if (parse_turn(line + 2, &turn) && pending && pending == turn &&
                before_deadline(atomic_load(&reply_until)) &&
                atomic_compare_exchange_strong(&waiting_turn, &pending, 0)) {
                answered_turn = turn;
                answered_until = xTaskGetTickCount() + pdMS_TO_TICKS(VOICE_TEXT_MS);
                return intent;
            }
        } else if (size > 10 && line[1] == 'T') {
            unsigned turn;
            if (parse_turn(line + 2, &turn) && answered_turn && turn == answered_turn &&
                before_deadline(answered_until)) {
                answered_turn = 0;
                size_t out = 0;
                for (size_t i = 10; i < size; i++) {
                    if (line[i] >= ' ' && line[i] <= '~') {
                        voice_text[out++] = line[i];
                    }
                }
                voice_text[out] = '\0';
                return out ? 'T' : 0;
            }
        }
    } else if (length && byte != '\r') {
        if (length < sizeof(line)) {
            line[length++] = byte;
        } else {
            length = 0;
        }
    }
    return 0;
}

bool board_voice_timed_out(void)
{
    unsigned turn = atomic_load(&waiting_turn);
    return turn && !before_deadline(atomic_load(&reply_until)) &&
           atomic_compare_exchange_strong(&waiting_turn, &turn, 0);
}

static bool voice_write(const char *data, size_t length)
{
    const TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(80);
    while (length && voice_output >= 0) {
        const ssize_t count = write(voice_output, data, length);
        if (count < 0) return false;
        data += count;
        length -= count;
        if (length) {
            if (!before_deadline(deadline)) return false;
            vTaskDelay(1);
        }
    }
    return length == 0;
}

static esp_codec_dev_handle_t open_mic(int sample_rate)
{
    esp_codec_dev_sample_info_t format = {
        .sample_rate = sample_rate,
        .bits_per_sample = BSP_AUDIO_DEFAULT_BITS_PER_SAMPLE,
        .channel = BSP_AUDIO_DEFAULT_CHANNELS,
    };
    esp_codec_dev_handle_t mic = bsp_audio_codec_microphone_init();
    if (!mic || esp_codec_dev_open(mic, &format) != ESP_CODEC_DEV_OK) {
        ESP_LOGW(TAG, "Failed to open microphone at %d Hz", sample_rate);
        return NULL;
    }
    if (esp_codec_dev_set_in_gain(mic, 30.0f) != ESP_CODEC_DEV_OK) {
        ESP_LOGW(TAG, "Failed to set microphone gain");
        esp_codec_dev_close(mic);
        return NULL;
    }
    return mic;
}

static inline int16_t voice_sample(const int16_t *frame)
{
    return (frame[0] + frame[1]) / BSP_AUDIO_DEFAULT_CHANNELS;
}

static bool capture_voice(int16_t *clip, char *packet)
{
    static uint32_t turn;
    static const char hex[] = "0123456789abcdef";
    if (!++turn) {
        ++turn;
    }
    esp_codec_dev_handle_t mic = open_mic(VOICE_SAMPLE_RATE);
    if (!mic) {
        return false;
    }
    char state[VOICE_SNAPSHOT_MAX];
    taskENTER_CRITICAL(&snapshot_lock);
    memcpy(state, snapshot, sizeof(state));
    taskEXIT_CRITICAL(&snapshot_lock);
    char begin[sizeof(state) + 12];
    const int length = snprintf(begin, sizeof(begin), state[0] ? "@B%08" PRIx32 " %s\n" : "@B%08" PRIx32 "\n",
                                turn, state);
    bool ok = voice_write(begin, length);
    atomic_fetch_or(&presses, BOARD_VOICE_LISTENING);
    packet[0] = '@';
    packet[1] = 'A';
    packet[VOICE_PACKET_BYTES - 1] = '\n';
    for (unsigned i = 0; ok && i < VOICE_MAX_PACKETS && (!i || atomic_load(&ai_held)); i++) {
        if (esp_codec_dev_read(mic, clip, VOICE_CAPTURE_SAMPLES * sizeof(*clip)) != ESP_CODEC_DEV_OK) {
            ok = false;
            break;
        }
        char *dst = packet + 2;
        for (unsigned frame = 0; frame < VOICE_CAPTURE_SAMPLES; frame += BSP_AUDIO_DEFAULT_CHANNELS) {
            const uint16_t sample = voice_sample(clip + frame);
            *dst++ = hex[(sample >> 4) & 15];
            *dst++ = hex[sample & 15];
            *dst++ = hex[sample >> 12];
            *dst++ = hex[(sample >> 8) & 15];
        }
        ok = voice_write(packet, VOICE_PACKET_BYTES);
    }
    esp_codec_dev_close(mic);
    if (ok) {
        atomic_store(&reply_until, xTaskGetTickCount() + pdMS_TO_TICKS(VOICE_REPLY_MS));
        atomic_store(&waiting_turn, turn);
        atomic_fetch_or(&presses, BOARD_VOICE_THINKING);
        if (voice_write("@E\n", 3)) {
            return true;
        }
        atomic_store(&waiting_turn, 0);
    }
    voice_write("@X\n", 3);
    return false;
}

#if AEROCUB_LOCAL_VOICE
static char capture_local_voice(int16_t *clip, int samples)
{
    esp_codec_dev_handle_t mic = open_mic(VOICE_SAMPLE_RATE);
    if (!mic) {
        return 0;
    }
    speech_reset();
    atomic_fetch_or(&presses, BOARD_VOICE_LISTENING);
    const int bytes = samples * BSP_AUDIO_DEFAULT_CHANNELS * sizeof(*clip);
    const int frames = VOICE_FRAMES * VOICE_MAX_PACKETS / samples;
    char intent = 0;
    for (int i = 0; i < frames && (!i || atomic_load(&ai_held)); i++) {
        if (esp_codec_dev_read(mic, clip, bytes) != ESP_CODEC_DEV_OK) {
            esp_codec_dev_close(mic);
            return 0;
        }
        if (!intent) {
            for (int s = 0; s < samples; s++) {
                clip[s] = voice_sample(clip + s * BSP_AUDIO_DEFAULT_CHANNELS);
            }
            intent = speech_detect(clip);
        }
    }
    esp_codec_dev_close(mic);
    if (!intent) {
        atomic_fetch_or(&presses, BOARD_VOICE_THINKING);
        // Give the decoder up to 300 ms of trailing silence after button release.
        memset(clip, 0, samples * sizeof(*clip));
        for (int s = samples; s <= 4800 && !intent; s += samples) {
            intent = speech_detect(clip);
        }
    }
    return intent ? intent : 'U';
}
#endif

static void check_audio(int16_t *clip, int bytes)
{
    esp_codec_dev_sample_info_t format = {
        .sample_rate = BSP_AUDIO_DEFAULT_SAMPLE_RATE,
        .bits_per_sample = BSP_AUDIO_DEFAULT_BITS_PER_SAMPLE,
        .channel = BSP_AUDIO_DEFAULT_CHANNELS,
    };
    esp_codec_dev_handle_t speaker = bsp_audio_codec_speaker_init();
    esp_codec_dev_handle_t mic = open_mic(format.sample_rate);
    const bool recording = mic != NULL;
    const bool playback = speaker && esp_codec_dev_open(speaker, &format) == ESP_CODEC_DEV_OK;
    if (playback) {
        esp_codec_dev_set_out_vol(speaker, 30);
    }

    int peak = 0;
    if (recording && esp_codec_dev_read(mic, clip, bytes) == ESP_CODEC_DEV_OK) {
        for (int i = 0; i < AUDIO_SAMPLES; ++i) {
            const int level = abs(clip[i]);
            peak = level > peak ? level : peak;
        }
        ESP_LOGI(TAG, "audio: microphone peak %d", peak);
        // shortcut: temporary diagnostic, remove once the mic clipping cause is known.
        for (int w = 0; w < 10; ++w) {
            int64_t sum = 0;
            int wpeak = 0, clipped = 0;
            const int per = AUDIO_SAMPLES / 10;
            for (int i = w * per; i < (w + 1) * per; ++i) {
                const int level = abs(clip[i]);
                wpeak = level > wpeak ? level : wpeak;
                clipped += level >= 32767;
                sum += (int64_t)clip[i];
            }
            ESP_LOGI(TAG, "mic win%d peak=%d clipped=%d mean=%d L0=%d R0=%d", w, wpeak, clipped,
                     (int)(sum / per), clip[w * per], clip[w * per + 1]);
        }
    } else {
        ESP_LOGW(TAG, "Microphone check failed");
    }

    if (peak < 128) {
        const float radians = 6.2831853f * 660.0f / BSP_AUDIO_DEFAULT_SAMPLE_RATE;
        for (int i = 0; i < AUDIO_FRAMES; ++i) {
            const int16_t sample = 4000.0f * sinf(radians * i) * (AUDIO_FRAMES - i) / AUDIO_FRAMES;
            for (int ch = 0; ch < BSP_AUDIO_DEFAULT_CHANNELS; ++ch) {
                clip[i * BSP_AUDIO_DEFAULT_CHANNELS + ch] = sample;
            }
        }
    }
    if (playback && esp_codec_dev_write(speaker, clip, bytes) == ESP_CODEC_DEV_OK) {
        ESP_LOGI(TAG, "audio: speaker playback");
    } else {
        ESP_LOGW(TAG, "Speaker check failed");
    }
    const bool vibrating = bsp_motor_set(true) == ESP_OK;
    // Allow the queued tail to leave the I2S DMA buffer before closing the codec.
    vTaskDelay(pdMS_TO_TICKS(60));
    if (vibrating) {
        bsp_motor_set(false);
    }
    if (recording) {
        esp_codec_dev_close(mic);
    }
    if (playback) {
        esp_codec_dev_close(speaker);
    }
}

// A cue plays while the AI button is held, so it skips the voice-capture guards.
static void play_sfx(pet_sfx_t sfx, bool cue)
{
    const unsigned duration_ms = pet_sfx_duration_ms(sfx);
    if (!duration_ms || (!cue && (atomic_load(&ai_held) || atomic_load(&audio_busy) ||
                                  atomic_load(&waiting_turn)))) {
        return;
    }
    enum {
        SFX_CHUNK_FRAMES = BSP_AUDIO_DEFAULT_SAMPLE_RATE / 50,
        SFX_CHUNK_SAMPLES = SFX_CHUNK_FRAMES * BSP_AUDIO_DEFAULT_CHANNELS,
    };
    const size_t chunk_bytes = SFX_CHUNK_SAMPLES * sizeof(int16_t);
    int16_t *chunk = heap_caps_malloc(chunk_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!chunk) {
        return;
    }
    const UBaseType_t prev_priority = uxTaskPriorityGet(NULL);
    if (prev_priority > 1) {
        vTaskPrioritySet(NULL, 1);
    }
    esp_codec_dev_sample_info_t format = {
        .sample_rate = BSP_AUDIO_DEFAULT_SAMPLE_RATE,
        .bits_per_sample = BSP_AUDIO_DEFAULT_BITS_PER_SAMPLE,
        .channel = BSP_AUDIO_DEFAULT_CHANNELS,
    };
    xSemaphoreTake(speaker_lock, portMAX_DELAY);
    esp_codec_dev_handle_t speaker = bsp_audio_codec_speaker_init();
    if (speaker && esp_codec_dev_open(speaker, &format) == ESP_CODEC_DEV_OK) {
        esp_codec_dev_set_out_vol(speaker, 85);
        const unsigned total_frames =
            (unsigned)((uint64_t)duration_ms * BSP_AUDIO_DEFAULT_SAMPLE_RATE / 1000U);
        bool aborted = false;
        for (unsigned pos = 0; pos < total_frames; pos += SFX_CHUNK_FRAMES) {
            if (!cue && (atomic_load(&ai_held) || atomic_load(&audio_busy))) {
                aborted = true;
                break;
            }
            const unsigned n =
                total_frames - pos < SFX_CHUNK_FRAMES ? total_frames - pos : SFX_CHUNK_FRAMES;
            pet_sfx_render(sfx, chunk, pos, n, BSP_AUDIO_DEFAULT_SAMPLE_RATE,
                           BSP_AUDIO_DEFAULT_CHANNELS);
            if (n < SFX_CHUNK_FRAMES) {
                memset(chunk + (size_t)n * BSP_AUDIO_DEFAULT_CHANNELS, 0,
                       (size_t)(SFX_CHUNK_FRAMES - n) * BSP_AUDIO_DEFAULT_CHANNELS * sizeof(*chunk));
            }
            if (esp_codec_dev_write(speaker, chunk, chunk_bytes) != ESP_CODEC_DEV_OK) {
                aborted = true;
                break;
            }
        }
        if (!aborted) {
            memset(chunk, 0, chunk_bytes);
            esp_codec_dev_write(speaker, chunk, chunk_bytes);
            // Allow the queued tail to leave the I2S DMA buffer before closing the codec.
            vTaskDelay(pdMS_TO_TICKS(40));
        }
        esp_codec_dev_close(speaker);
    }
    xSemaphoreGive(speaker_lock);
    vTaskPrioritySet(NULL, prev_priority);
    heap_caps_free(chunk);
}

// Reads exactly size bytes unless the stream ends; returns the count read.
static size_t read_full(int fd, uint8_t *dst, size_t size)
{
    size_t got = 0;
    while (got < size) {
        const ssize_t count = read(fd, dst + got, size - got);
        if (count <= 0) {
            break;
        }
        got += count;
    }
    return got;
}

void board_speaker_play(int fd)
{
    enum {
        IN_RATE = 16000,
        UP = BSP_AUDIO_DEFAULT_SAMPLE_RATE / IN_RATE,
        IN_SAMPLES = IN_RATE / 50,            // 20 ms of mono 16 kHz input
        PREBUFFER = IN_SAMPLES * 10,          // 200 ms absorbs Wi-Fi and relay polling jitter
        OUT_SAMPLES = IN_SAMPLES * UP * BSP_AUDIO_DEFAULT_CHANNELS,
    };
    // The capture task owns the codec until the push finishes; give it a moment before giving up.
    if (!speaker_lock) {
        return;  // board_io_start has not run yet
    }
    int tries = 0;
    while (atomic_exchange(&audio_busy, true)) {
        if (++tries > 20) {
            ESP_LOGW(TAG, "speaker stream dropped: audio busy");
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    int16_t *in = heap_caps_malloc(PREBUFFER * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    int16_t *out = heap_caps_malloc(OUT_SAMPLES * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    // A playing sound effect sees audio_busy within one 20 ms chunk and releases the codec.
    xSemaphoreTake(speaker_lock, portMAX_DELAY);
    esp_codec_dev_sample_info_t format = {
        .sample_rate = BSP_AUDIO_DEFAULT_SAMPLE_RATE,
        .bits_per_sample = BSP_AUDIO_DEFAULT_BITS_PER_SAMPLE,
        .channel = BSP_AUDIO_DEFAULT_CHANNELS,
    };
    esp_codec_dev_handle_t speaker = bsp_audio_codec_speaker_init();
    if (in && out && speaker && esp_codec_dev_open(speaker, &format) == ESP_CODEC_DEV_OK) {
        esp_codec_dev_set_out_vol(speaker, 85);
        size_t have = read_full(fd, (uint8_t *)in, PREBUFFER * sizeof(int16_t)) / sizeof(int16_t);
        size_t pos = 0;
        unsigned chunks = 0;
        while (pos < have) {
            const size_t n = have - pos < IN_SAMPLES ? have - pos : IN_SAMPLES;
            memset(out, 0, OUT_SAMPLES * sizeof(int16_t));
            for (size_t i = 0; i < n * UP; ++i) {
                for (int ch = 0; ch < BSP_AUDIO_DEFAULT_CHANNELS; ++ch) {
                    out[i * BSP_AUDIO_DEFAULT_CHANNELS + ch] = in[pos + i / UP];
                }
            }
            if (esp_codec_dev_write(speaker, out, OUT_SAMPLES * sizeof(int16_t)) != ESP_CODEC_DEV_OK) {
                break;
            }
            ++chunks;
            pos += n;
            if (pos == have) {
                have = read_full(fd, (uint8_t *)in, IN_SAMPLES * sizeof(int16_t)) / sizeof(int16_t);
                pos = 0;
            }
        }
        memset(out, 0, OUT_SAMPLES * sizeof(int16_t));
        esp_codec_dev_write(speaker, out, OUT_SAMPLES * sizeof(int16_t));
        vTaskDelay(pdMS_TO_TICKS(40));
        esp_codec_dev_close(speaker);
        ESP_LOGW(TAG, "speaker stream: %u ms", chunks * 20);
    } else {
        ESP_LOGW(TAG, "speaker stream unavailable");
    }
    xSemaphoreGive(speaker_lock);
    heap_caps_free(in);
    heap_caps_free(out);
    atomic_store(&audio_busy, false);
}

static void audio_worker(void *context)
{
    (void)context;
#if AEROCUB_LOCAL_VOICE
    const int local_samples = speech_init(VOICE_SAMPLE_RATE / 4);
#endif
    TickType_t last_snapshot = xTaskGetTickCount();

    for (;;) {
        const bool notified = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2000)) != 0;
        const uint32_t lease = atomic_load(&relay_until);
        const bool use_relay = lease && before_deadline(lease);
        if (!atomic_load(&audio_busy)) {
            const pet_sfx_t sfx = (pet_sfx_t)atomic_exchange(&pending_sfx, PET_SFX_NONE);
            if (sfx != PET_SFX_NONE) {
                play_sfx(sfx, false);
            }
            const TickType_t now = xTaskGetTickCount();
            if ((!notified || now - last_snapshot >= pdMS_TO_TICKS(2000)) &&
                use_relay && !atomic_load(&audio_busy)) {
                last_snapshot = now;
                // Idle state updates let the relay start the next agent session with current care values.
                // This task also writes the audio packets, so the line never interleaves with them.
                char line[VOICE_SNAPSHOT_MAX + 5] = "@S ";
                taskENTER_CRITICAL(&snapshot_lock);
                memcpy(line + 3, snapshot, sizeof(snapshot));
                taskEXIT_CRITICAL(&snapshot_lock);
                const size_t length = strlen(line);
                line[length] = '\n';
                if (length > 3) {
                    voice_write(line, length + 1);
                }
            }
            if (!atomic_load(&audio_busy)) {
                continue;
            }
            ulTaskNotifyTake(pdTRUE, 0);
        }
#if !CONFIG_AEROCUB_SIMULATOR
        play_sfx(PET_SFX_RECORD, true);
#endif
        int samples = use_relay ? VOICE_CAPTURE_SAMPLES : AUDIO_SAMPLES;
#if AEROCUB_LOCAL_VOICE
        if (!use_relay && local_samples) {
            samples = local_samples * BSP_AUDIO_DEFAULT_CHANNELS;
        }
#endif
        const size_t bytes = samples * sizeof(int16_t);
        int16_t *clip = heap_caps_malloc(bytes + (use_relay ? VOICE_PACKET_BYTES : 0),
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!clip) {
            ESP_LOGW(TAG, "Audio buffer unavailable");
            atomic_fetch_or(&presses, BOARD_VOICE_ERROR);
            atomic_store(&audio_busy, false);
            continue;
        }
        if (use_relay) {
            if (!capture_voice(clip, (char *)clip + bytes)) {
                atomic_fetch_or(&presses, BOARD_VOICE_ERROR);
            }
#if AEROCUB_LOCAL_VOICE
        } else if (local_samples) {
            const char intent = capture_local_voice(clip, local_samples);
            if (intent) {
                atomic_store(&local_reply, intent);
            } else {
                atomic_fetch_or(&presses, BOARD_VOICE_ERROR);
            }
            ESP_LOGI(TAG, "Offline voice headroom: internal=%zu psram=%zu audio_stack=%u",
                     heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                     heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT),
                     (unsigned)uxTaskGetStackHighWaterMark(NULL));
#endif
        } else {
            atomic_fetch_or(&presses, BOARD_AI_PRESSED);
            check_audio(clip, bytes);
        }
        heap_caps_free(clip);
        atomic_store(&audio_busy, false);
#if CONFIG_AEROCUB_SIMULATOR
        ESP_LOGI(TAG, "budget: audio_stack=%u", (unsigned)uxTaskGetStackHighWaterMark(NULL));
#endif
    }
}

void pet_sfx_play(pet_sfx_t sfx)
{
#if CONFIG_AEROCUB_SIMULATOR
    // Keep emulator frame-pacing and CPU instruction budgets deterministic.
    (void)sfx;
#else
    if (!audio_task || sfx == PET_SFX_NONE || atomic_load(&ai_held) ||
        atomic_load(&audio_busy) || atomic_load(&waiting_turn)) {
        return;
    }
    atomic_store(&pending_sfx, (unsigned)sfx);
    xTaskNotifyGive(audio_task);
#endif
}

static void button_pressed(void *button, void *context)
{
    (void)button;
    const unsigned key = (uintptr_t)context;
    if (key == BOARD_AI_PRESSED) {
        atomic_store(&ai_held, true);
#if AEROCUB_LOCAL_VOICE
        if (atomic_load(&local_reply)) {
            return;
        }
#endif
        if (audio_task && !atomic_load(&waiting_turn) && !atomic_exchange(&audio_busy, true)) {
            xTaskNotifyGive(audio_task);
        }
    } else {
        atomic_fetch_or(&presses, key);
    }
}

static void ai_released(void *button, void *context)
{
    (void)button;
    (void)context;
    atomic_store(&ai_held, false);
}

void board_io_start(int output_fd)
{
    voice_output = output_fd;
    speaker_lock = xSemaphoreCreateMutex();
#if AEROCUB_LOCAL_VOICE
    // ESP32-S31 executes ESP-SR's SIMD instructions on core 1.
    const BaseType_t started = xTaskCreatePinnedToCore(audio_worker, "aerocub_audio", 8192,
                                                       NULL, 4, &audio_task, 1);
#else
    const BaseType_t started = xTaskCreate(audio_worker, "aerocub_audio", 4096, NULL, 4, &audio_task);
#endif
    if (started != pdPASS) {
        ESP_LOGW(TAG, "Audio check task unavailable");
    }

    button_handle_t ai[BSP_BUTTON_NUM];
    if (bsp_iot_button_create(ai, NULL, BSP_BUTTON_NUM) != ESP_OK ||
        iot_button_register_cb(ai[BSP_BUTTON_AI], BUTTON_PRESS_DOWN, NULL,
                               button_pressed, (void *)BOARD_AI_PRESSED) != ESP_OK ||
        iot_button_register_cb(ai[BSP_BUTTON_AI], BUTTON_PRESS_UP, NULL, ai_released, NULL) != ESP_OK) {
        ESP_LOGW(TAG, "AI button setup failed");
    }

    const button_config_t config = {0};
    const button_gpio_config_t gpio = {
        .gpio_num = BSP_BUTTON_BOOT_GPIO, .active_level = BSP_BUTTON_ACTIVE_LEVEL,
        .enable_power_save = true,
    };
    button_handle_t boot;
    if (iot_button_new_gpio_device(&config, &gpio, &boot) != ESP_OK ||
        iot_button_register_cb(boot, BUTTON_PRESS_DOWN, NULL,
                               button_pressed, (void *)BOARD_BOOT_PRESSED) != ESP_OK) {
        ESP_LOGW(TAG, "BOOT button setup failed");
    }
}

unsigned board_io_take_presses(void)
{
    return atomic_exchange(&presses, 0);
}
