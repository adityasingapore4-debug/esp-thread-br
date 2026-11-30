#pragma once
#include <stdbool.h>
#include <stdint.h>
/* Narrow SDK boundary: the caller preserves the original owner scan identity.
 * The SDK translation unit deliberately does not include Gateway wifi_config_t. */
typedef struct { uint64_t epoch, serial; } real_scan_token_t;
typedef struct { uint8_t ssid_len, security; int8_t rssi; uint8_t channel, ssid[32]; } real_scan_entry_t;
typedef struct { real_scan_token_t token; uint8_t count; bool truncated; real_scan_entry_t entries[8]; } real_scan_result_t;
bool real_scan_start(void);
bool real_scan_submit(real_scan_token_t token);
bool real_scan_receive(real_scan_result_t *result);
