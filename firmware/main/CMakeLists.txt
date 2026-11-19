idf_build_get_property(local_voice AEROCUB_LOCAL_VOICE)
if(local_voice)
    set(voice_component speech)
endif()

idf_component_register(
    SRCS "main.c" "blob_model.c" "care_objects.c" "enclosure.c" "attention.c" "board_io.c"
    PRIV_REQUIRES log heap esp_timer esp_psram esp_driver_uart vfs ${voice_component}
    EMBED_FILES "assets/meadow.jpg" "assets/lagoon.jpg" "assets/glasshouse.jpg"
)

if(local_voice)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE AEROCUB_LOCAL_VOICE=1)
endif()
