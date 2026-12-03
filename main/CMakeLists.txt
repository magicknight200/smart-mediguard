
idf_component_register(
    SRCS "main.c" "medication.c"
    PRIV_REQUIRES spi_flash joltwallet__littlefs json
    INCLUDE_DIRS ""
)
