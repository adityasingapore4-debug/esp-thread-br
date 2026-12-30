idf_component_register(SRCS "esp_ot_br.c" "gateway_reset_boot.c" "dev_heap_diagnostics.c"
                       INCLUDE_DIRS "."
                       REQUIRES universal_node_gateway universal_node_cli provisioning_v2 system_reset p4_server_identity esp_ot_cli_extension mdns
                       PRIV_REQUIRES spiffs heap esp_wifi esp_rom gateway_wifi_synthetic_selftest
                       EMBED_TXTFILES ${project_dir}/server_certs/ca_cert.pem
                       )

if(CONFIG_UN_GATEWAY_DEV_P4_TLS_SMOKE)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_wifi_init")
endif()

if(CONFIG_UN_GATEWAY_DEV_PSRAM)
    idf_component_optional_requires(PRIVATE esp_psram esp_https_server)
endif()

# The component edge is unconditional for IDF early dependency expansion.
# Source inclusion and the actual startup hooks remain profile-gated.
if(CONFIG_UN_GATEWAY_DEV_WIFI_SYNTHETIC_SELFTEST)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE ADR091_SYNTHETIC_RUNTIME_SELFTEST=1)
endif()
