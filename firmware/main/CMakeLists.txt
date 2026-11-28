idf_build_get_property(local_voice AEROCUB_LOCAL_VOICE)
if(local_voice)
    set(voice_component speech)
endif()
idf_build_get_property(pet_link AEROCUB_PET_LINK)
if(pet_link)
    set(link_component pet_link)
endif()

idf_build_get_property(camera AEROCUB_CAMERA)
if(camera)
    set(camera_component camera)
endif()

idf_component_register(
    SRCS "main.c" "blob_model.c" "care_objects.c" "enclosure.c" "attention.c" "board_io.c" "pet_profile.c"
    PRIV_REQUIRES log heap esp_timer esp_psram esp_driver_uart esp_partition vfs ${voice_component} ${link_component} ${camera_component}
    EMBED_FILES "assets/meadow.jpg" "assets/lagoon.jpg" "assets/glasshouse.jpg" "assets/astonished.pcm"
)

if(camera)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE AEROCUB_CAMERA=1)
endif()
if(local_voice)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE AEROCUB_LOCAL_VOICE=1)
endif()
if(pet_link)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE AEROCUB_PET_LINK=1)
endif()
target_sources(${COMPONENT_LIB} PRIVATE "pet_sfx.c")
