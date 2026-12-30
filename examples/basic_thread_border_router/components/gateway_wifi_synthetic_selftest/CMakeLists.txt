# IDF expands REQUIRES before sdkconfig is available. Declare the complete
# dependency graph in every branch; only source selection is config-dependent.
# These components are already part of the Gateway profile. Default builds
# still contain no synthetic runtime sources or startup hook.
set(wifi_fixture_requires esp_timer freertos esp_hw_support ble_bridge device_core auth_domains
    node_identity control_frame operation_context response_profile
    response_transfer control_response_consumer esp_wifi esp_netif nvs_flash lwip)
set(foundation "${CMAKE_CURRENT_LIST_DIR}/../gateway_wifi_foundation")
if(CONFIG_UN_GATEWAY_DEV_WIFI_BLE_QUALIFICATION)
    idf_component_register(SRCS
        "gateway_wifi_reset_only.c"
        "gateway_wifi_reset_driver.c"
        "${foundation}/wifi_store_nvs.c"
        "${foundation}/wifi_reset_driver.c"
        "${foundation}/test/connected/wifi_ble_runtime.c"
        "${foundation}/wifi_owner_handoff.c"
        "${foundation}/wifi_command_qualification.c"
        "${foundation}/wifi_codec.c"
        "${foundation}/wifi_transaction.c"
        "${foundation}/wifi_store.c"
        "${foundation}/wifi_recovery.c"
        INCLUDE_DIRS "${foundation}/test/connected"
        PRIV_INCLUDE_DIRS "${foundation}"
        REQUIRES ${wifi_fixture_requires})
    if(CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN)
        target_sources(${COMPONENT_LIB} PRIVATE
            "${foundation}/test/connected/wifi_real_scan.c")
    endif()
    if(CONFIG_UN_GATEWAY_DEV_WIFI_PERSISTENCE)
        target_compile_definitions(${COMPONENT_LIB} PRIVATE WIFI_NVS_REAL_DEVELOPMENT_PERSISTENCE=1)
    endif()
    # Native S32C1I is restricted to the owner control word in internal
    # DRAM, enforced by wifi_owner_handoff_init. Leave the IDF PSRAM
    # workaround active for every other TU (including recovery and runtime).
    if(CONFIG_IDF_TARGET_ESP32S3 AND CONFIG_STDATOMIC_S32C1I_SPIRAM_WORKAROUND)
        set_property(SOURCE "${foundation}/wifi_owner_handoff.c"
                     APPEND PROPERTY COMPILE_OPTIONS "-mno-disable-hardware-atomics")
    endif()
elseif(CONFIG_UN_GATEWAY_DEV_WIFI_SYNTHETIC_SELFTEST)
    idf_component_register(SRCS
        "gateway_wifi_reset_only.c"
        "gateway_wifi_reset_driver.c"
        "${foundation}/wifi_store_nvs.c"
        "${foundation}/wifi_reset_driver.c"
        "${foundation}/test/idf_runtime/main/runtime_owner.c"
        "${foundation}/wifi_codec.c"
        "${foundation}/wifi_transaction.c"
        "${foundation}/wifi_store.c"
        "${foundation}/wifi_recovery.c"
        INCLUDE_DIRS "${foundation}/test/idf_runtime/main"
        PRIV_INCLUDE_DIRS "${foundation}"
        REQUIRES ${wifi_fixture_requires})
    target_compile_definitions(${COMPONENT_LIB} PRIVATE ADR091_SYNTHETIC_RUNTIME_SELFTEST=1)
else()
    idf_component_register(SRCS "gateway_wifi_reset_only.c" "gateway_wifi_reset_driver.c"
        "${foundation}/wifi_store_nvs.c"
        "${foundation}/wifi_reset_driver.c"
        INCLUDE_DIRS "." PRIV_INCLUDE_DIRS "${foundation}"
        REQUIRES ${wifi_fixture_requires})
endif()
target_include_directories(${COMPONENT_LIB} PUBLIC "${CMAKE_CURRENT_LIST_DIR}")
