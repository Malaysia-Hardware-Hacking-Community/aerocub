idf_component_register(
    SRCS "pet_link.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp-mosaico-bsp esp_timer mosaico_interaction mosaico_peer_link
)
