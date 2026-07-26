idf_component_register(
    SRCS
        "main.c"

    INCLUDE_DIRS
        "."

    PRIV_REQUIRES
        protocol
        esp_driver_uart
)