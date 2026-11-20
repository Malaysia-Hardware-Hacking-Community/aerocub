#pragma once

#include <stdbool.h>
#include "blob_model.h"

enum { PET_NAME_MAX = 16 };
typedef enum { PET_ORGANIC, PET_INORGANIC, PET_HYBRID } pet_kind_t;

typedef struct {
    char name[PET_NAME_MAX + 1];
    uint8_t enclosure, kind;
    blob_appearance_t appearance;
} pet_profile_t;

bool pet_profile_load(pet_profile_t *profile);
bool pet_profile_save(const pet_profile_t *profile);
