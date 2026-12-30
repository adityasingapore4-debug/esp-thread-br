#pragma once
#include "sdkconfig.h"
#if !defined(UN_ADR091_PHYSICAL_BLE_QUALIFICATION) || !defined(UN_ADR091_COMMAND_QUALIFICATION)
#error "Explicit build-wide DEV qualification required"
#endif
#include <stdbool.h>
/* Boot lifetime only; called once before BLE host startup. */
bool wifi_ble_runtime_start(void);

#if CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN
typedef enum {
    WIFI_BLE_RESET_IDLE, WIFI_BLE_RESET_PENDING,
    WIFI_BLE_RESET_COMPLETE, WIFI_BLE_RESET_FAILED
} wifi_ble_reset_status_t;
/* Future reset lifecycle only, after verified RESET_PENDING. No reset ingress
 * or marker mutation is provided here. The existing owner task stays parked. */
bool wifi_ble_factory_reset_begin(void);
wifi_ble_reset_status_t wifi_ble_factory_reset_status(void);
/* Reset-only early boot, before normal runtime/worker/transport startup. NVS
 * must already be initialized by its owner; no services are published. */
bool wifi_ble_factory_reset_early(void);
/* Called only after the canonical BLE carrier has started. */
bool wifi_ble_start_real_scan(void);
#endif
