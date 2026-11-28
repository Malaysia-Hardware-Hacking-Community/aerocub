# Aerocub sources live in the Aerocub repository; this project only wraps them as a Mosaico IDEA.
if(NOT AEROCUB_MAIN)
    set(AEROCUB_MAIN "${CMAKE_CURRENT_LIST_DIR}/../../../../aerocub/firmware/main")
endif()
get_filename_component(AEROCUB_CAMERA_DIR "${AEROCUB_MAIN}/../camera" ABSOLUTE)
set(aerocub_sources main.c blob_model.c care_objects.c enclosure.c attention.c board_io.c pet_profile.c pet_sfx.c)
list(TRANSFORM aerocub_sources PREPEND "${AEROCUB_MAIN}/")
idf_component_register(
    SRCS "idea_main.c" ${aerocub_sources} "${AEROCUB_CAMERA_DIR}/camera.cpp"
    INCLUDE_DIRS "${AEROCUB_MAIN}" "${AEROCUB_CAMERA_DIR}"
    PRIV_REQUIRES log heap esp_timer esp_psram esp_driver_uart esp_partition vfs
        esp_iris esp_mosaico_app_recovery nvs_flash esp_wifi esp_netif esp_event lwip
    EMBED_FILES "${AEROCUB_MAIN}/assets/meadow.jpg" "${AEROCUB_MAIN}/assets/lagoon.jpg"
        "${AEROCUB_MAIN}/assets/glasshouse.jpg" "${AEROCUB_MAIN}/assets/astonished.pcm")
# Aerocub keeps its own app_main; idea_main.c starts the Vibe Mode recovery hooks first.
set_source_files_properties("${AEROCUB_MAIN}/main.c" PROPERTIES COMPILE_DEFINITIONS "app_main=aerocub_app_main;AEROCUB_CAMERA=1")
# Wi-Fi credentials come from the build environment so they never land in tracked files.
target_compile_definitions(${COMPONENT_LIB} PRIVATE
    AEROCUB_WIFI_SSID="$ENV{AEROCUB_WIFI_SSID}" AEROCUB_WIFI_PASS="$ENV{AEROCUB_WIFI_PASS}")
