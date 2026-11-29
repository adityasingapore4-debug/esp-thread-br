#pragma once
#if !defined(UN_ADR091_PHYSICAL_BLE_QUALIFICATION) || !defined(UN_ADR091_COMMAND_QUALIFICATION)
#error "Explicit build-wide DEV qualification required"
#endif
#include <stdbool.h>
/* Boot lifetime only; called once before BLE host startup. */
bool wifi_ble_runtime_start(void);
