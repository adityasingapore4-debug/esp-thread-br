# IDF expands REQUIRES before sdkconfig is available. Declare the complete
# dependency graph in every branch; only source selection is config-dependent.
# These components are already part of the Gateway profile. Default builds
# still contain no synthetic runtime sources or startup hook.
set(wifi_fixture_requires esp_timer freertos ble_bridge device_core auth_domains
    node_identity control_frame operation_context response_profile
    response_transfer control_response_consumer)
if(CONFIG_UN_GATEWAY_DEV_WIFI_BLE_QUALIFICATION)
    set(foundation "${CMAKE_CURRENT_LIST_DIR}/../gateway_wifi_foundation")
    idf_component_register(SRCS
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
elseif(CONFIG_UN_GATEWAY_DEV_WIFI_SYNTHETIC_SELFTEST)
    set(foundation "${CMAKE_CURRENT_LIST_DIR}/../gateway_wifi_foundation")
    idf_component_register(SRCS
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
    idf_component_register(REQUIRES ${wifi_fixture_requires})
endif()
