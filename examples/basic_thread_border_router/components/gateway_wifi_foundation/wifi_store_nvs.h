#ifndef GATEWAY_WIFI_STORE_NVS_H
#define GATEWAY_WIFI_STORE_NVS_H
#include "wifi_store.h"
#include "nvs.h"
typedef struct { nvs_handle_t handle; bool opened, writable, uncertain; } wifi_nvs_adapter_t;
/* Caller owns nvs_flash_init lifecycle. This adapter never initializes, erases or
 * deinitializes a shared partition, provisions keys or registers a service.
 * Writes are locked off unless explicitly compiled for the isolated synthetic
 * NVS test or the separate physical BLE disposable-fixture profile. The latter
 * validates each encoded record against its fixed disposable credential list.
 * Neither switch is allowed for production. */
wifi_store_io_t wifi_nvs_boundary(wifi_nvs_adapter_t *);
void wifi_nvs_close(wifi_nvs_adapter_t *);
/* Reset cleanup only after exclusive access is established. Fences normal
 * adapter operations for the boot and removes only the two owned slot keys.
 * An uncertain outcome requires a fresh NVS lifetime before retrying. */
bool wifi_nvs_reset_cleanup(wifi_nvs_adapter_t *);
/* Only after wifi_nvs_reset_cleanup has fenced normal storage. Retires the
 * historical CLI ssid/password keys without erasing other wifi_config data. */
bool wifi_nvs_reset_legacy_cli_cleanup(wifi_nvs_adapter_t *);
/* Read only after worker quiescence, or on that same worker. Uncertainty is
 * also latched for the process/NVS lifetime; replacing an adapter cannot clear
 * it. Only the existing external NVS owner initializes storage on actual boot. */
bool wifi_nvs_restart_required(void *);
#endif
