idf_component_register(
    SRCS "main.c" "blob_model.c" "care_objects.c" "enclosure.c" "attention.c" "board_io.c"
    PRIV_REQUIRES log heap esp_timer esp_psram esp_driver_uart vfs
    EMBED_FILES "assets/meadow.jpg" "assets/lagoon.jpg" "assets/glasshouse.jpg"
)
