idf_component_register(
    SRCS
        "src/ntrip_compact_failures.c"
        "src/ntrip_compact_services.c"
        "src/ntrip_credential_management.c"
        "src/ntrip_generated_services.c"
        "src/ntrip_geographic_blacklist.c"
        "src/ntrip_geographic_filtering.c"
        "src/ntrip_gga.c"
        "src/ntrip_payment_priority.c"
        "src/ntrip_platform_espidf.c"
        "src/ntrip_stream_parser.c"
        "src/ntrip_utils.c"
        "src/ntrip_versioning.c"
    INCLUDE_DIRS
        "include"
    PRIV_INCLUDE_DIRS
        "src"
    REQUIRES
        esp-tls
        mbedtls
        nvs_flash
        esp_timer
        log
)

target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-unused-function -Wno-unused-variable -Wno-format-truncation)
