#include "pet_profile.h"

#include <stddef.h>

#include "enclosure.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_rom_crc.h"
#include "sdkconfig.h"

#if !CONFIG_PARTITION_TABLE_CUSTOM
#error "Aerocub setup requires the custom partition table. See docs/bring-up.md."
#endif

typedef struct {
    uint32_t format;
    pet_profile_t profile;
    uint8_t reserved[3];
    uint32_t checksum;
} profile_record_t;

enum { PROFILE_V1 = 0x31414243 };
_Static_assert(sizeof(profile_record_t) == 44 && offsetof(profile_record_t, checksum) == 40,
               "Keep the on-flash profile layout stable");

static bool valid_profile(const pet_profile_t *profile)
{
    const blob_appearance_t *look = &profile->appearance;
    if (profile->enclosure >= ENCLOSURE_COUNT || profile->kind > PET_HYBRID ||
        (look->metal_parts & ~BLOB_METAL_MASK) ||
        (profile->kind == PET_ORGANIC && look->metal_parts) ||
        (profile->kind == PET_INORGANIC && look->metal_parts != BLOB_METAL_MASK)) {
        return false;
    }
    for (unsigned i = 0; i < BLOB_PART_COUNT; i++) {
        if (look->choice[i] >= blob_parts[i].count ||
            (i < BLOB_PART_COLOR && look->tint[i] > BLOB_COLOR_COUNT)) {
            return false;
        }
    }
    for (unsigned i = 0; i <= PET_NAME_MAX; i++) {
        const char c = profile->name[i];
        if (!c) {
            return i > 0 && profile->name[i - 1] != ' ';
        }
        if (i == PET_NAME_MAX || !((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                                   (c >= '0' && c <= '9') || (c == ' ' && i > 0))) {
            return false;
        }
    }
    return false;
}

static const esp_partition_t *profile_partition(void)
{
    return esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, "pet_profile");
}

static uint32_t checksum(const profile_record_t *record)
{
    return esp_rom_crc32_le(0, (const uint8_t *)record, offsetof(profile_record_t, checksum));
}

bool pet_profile_load(pet_profile_t *profile)
{
    profile_record_t record;
    const esp_partition_t *partition = profile_partition();
    if (!partition || esp_partition_read(partition, 0, &record, sizeof(record)) != ESP_OK ||
        record.format != PROFILE_V1 || record.checksum != checksum(&record) ||
        !valid_profile(&record.profile)) {
        return false;
    }
    *profile = record.profile;
    return true;
}

bool pet_profile_save(const pet_profile_t *profile)
{
    const esp_partition_t *partition = profile_partition();
    if (!partition) {
        ESP_LOGE("aerocub", "Missing pet_profile partition. Flash the full firmware image.");
        return false;
    }
    if (!valid_profile(profile)) {
        return false;
    }
    profile_record_t record = {.format = PROFILE_V1, .profile = *profile};
    record.checksum = checksum(&record);
    return esp_partition_erase_range(partition, 0, partition->erase_size) == ESP_OK &&
           esp_partition_write(partition, 0, &record, sizeof(record)) == ESP_OK &&
           pet_profile_load(&record.profile);
}
