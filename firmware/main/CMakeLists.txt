idf_build_get_property(local_voice AEROCUB_LOCAL_VOICE)
if(local_voice)
    set(voice_component speech)
endif()
idf_build_get_property(pet_link AEROCUB_PET_LINK)
if(pet_link)
    set(link_component pet_link)
endif()

idf_component_register(
    SRCS "main.c" "blob_model.c" "care_objects.c" "enclosure.c" "attention.c" "board_io.c" "pet_profile.c" "modules.c"
    PRIV_REQUIRES log heap esp_timer esp_psram esp_driver_uart esp_partition vfs mosaico_module_interact ${voice_component} ${link_component}
    EMBED_FILES "assets/meadow.jpg" "assets/lagoon.jpg" "assets/glasshouse.jpg"
)

if(local_voice)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE AEROCUB_LOCAL_VOICE=1)
endif()
if(pet_link)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE AEROCUB_PET_LINK=1)
endif()
