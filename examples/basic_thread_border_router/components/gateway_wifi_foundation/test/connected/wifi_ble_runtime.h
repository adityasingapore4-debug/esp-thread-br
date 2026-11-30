#pragma once
#if !defined(UN_ADR091_PHYSICAL_BLE_QUALIFICATION) || !defined(UN_ADR091_COMMAND_QUALIFICATION)
#error "Explicit build-wide DEV qualification required"
#endif
#include <stdbool.h>
/* Boot lifetime only; called once before BLE host startup. */
bool wifi_ble_runtime_start(void);

#if CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN
/* Called only after the canonical BLE carrier has started. */
bool wifi_ble_start_real_scan(void);
#endif
