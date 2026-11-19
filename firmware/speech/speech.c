#include "speech.h"

#include <stdbool.h>

#include "esp_log.h"
#include "esp_mn_models.h"
#include "esp_mn_speech_commands.h"
#include "esp_partition.h"
#include "model_path.h"

static const char *TAG = "aerocub_speech";
static const esp_mn_iface_t *recognizer;
static model_iface_data_t *model;

static const struct {
    const char *phrase;
    char intent;
} commands[] = {
    {"hello", 'G'},
    {"how are you", 'M'},
    {"what do you need", 'N'},
    {"are you hungry", 'H'},
    {"are you tired", 'E'},
    {"do you want to play", 'P'},
    {"are you clean", 'B'},
    {"where are you", 'L'},
};

int speech_init(int max_samples)
{
    const esp_partition_t *partition =
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "model");
    uint32_t count;
    if (!partition || esp_partition_read(partition, 0, &count, sizeof(count)) != ESP_OK ||
        !count || count > 16) {
        ESP_LOGW(TAG, "Flash the ESP-SR model image to enable offline voice");
        return 0;
    }
    srmodel_list_t *models = esp_srmodel_init("model");
    if (!models) {
        ESP_LOGW(TAG, "Could not read the speech model partition");
        return 0;
    }
    char *name = esp_srmodel_filter(models, ESP_MN_PREFIX, ESP_MN_ENGLISH);
    recognizer = name ? esp_mn_handle_from_name(name) : NULL;
    model = recognizer ? recognizer->create(name, 4500) : NULL;
    if (model) {
        const int samples = recognizer->get_samp_chunksize(model);
        if (samples > 0 && samples <= max_samples &&
            esp_mn_commands_alloc(recognizer, model) == ESP_OK) {
            bool registered = true;
            for (unsigned i = 0; i < sizeof(commands) / sizeof(*commands); i++) {
                if (esp_mn_commands_add(i + 1, commands[i].phrase) != ESP_OK) {
                    registered = false;
                    break;
                }
            }
            if (registered && !esp_mn_commands_update()) {
                ESP_LOGI(TAG, "Offline voice ready (%s, %d samples per frame)", name, samples);
                return samples;
            }
            esp_mn_commands_free();
        }
        recognizer->destroy(model);
        model = NULL;
    }
    esp_srmodel_deinit(models);
    ESP_LOGW(TAG, "Could not initialize English speech commands");
    return 0;
}

void speech_reset(void)
{
    recognizer->clean(model);
}

char speech_detect(int16_t *pcm)
{
    if (recognizer->detect(model, pcm) != ESP_MN_STATE_DETECTED) {
        return 0;
    }
    esp_mn_results_t *result = recognizer->get_results(model);
    if (!result || result->num < 1) {
        return 0;
    }
    const unsigned id = result->command_id[0];
    return id && id <= sizeof(commands) / sizeof(*commands) ? commands[id - 1].intent : 0;
}
