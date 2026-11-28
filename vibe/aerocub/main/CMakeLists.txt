# Aerocub sources live in the Aerocub repository; this project only wraps them as a Mosaico IDEA.
if(NOT AEROCUB_MAIN)
    set(AEROCUB_MAIN "${CMAKE_CURRENT_LIST_DIR}/../../../../aerocub/firmware/main")
endif()
set(aerocub_sources main.c blob_model.c care_objects.c enclosure.c attention.c board_io.c pet_profile.c)
list(TRANSFORM aerocub_sources PREPEND "${AEROCUB_MAIN}/")
idf_component_register(
    SRCS "idea_main.c" ${aerocub_sources}
    INCLUDE_DIRS "${AEROCUB_MAIN}"
    PRIV_REQUIRES log heap esp_timer esp_psram esp_driver_uart esp_partition vfs
        esp_iris esp_mosaico_app_recovery nvs_flash
    EMBED_FILES "${AEROCUB_MAIN}/assets/meadow.jpg" "${AEROCUB_MAIN}/assets/lagoon.jpg"
        "${AEROCUB_MAIN}/assets/glasshouse.jpg")
# Aerocub keeps its own app_main; idea_main.c starts the Vibe Mode recovery hooks first.
set_source_files_properties("${AEROCUB_MAIN}/main.c" PROPERTIES COMPILE_DEFINITIONS "app_main=aerocub_app_main")
