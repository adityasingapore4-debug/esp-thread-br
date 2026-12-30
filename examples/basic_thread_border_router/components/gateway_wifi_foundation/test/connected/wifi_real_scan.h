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
/* Factory-reset owner only. Admission closes immediately; the existing radio
 * worker drains queued/running scan and association work before SDK cleanup. */
typedef enum { REAL_RESET_WAIT, REAL_RESET_ACTIVE, REAL_RESET_ABSENT,
               REAL_RESET_FAILED } real_reset_start_t;
real_reset_start_t real_radio_reset_begin(void);
bool real_radio_reset_quiescent(void);
bool real_radio_reset_failed(void);
/* Called only after quiescence, or on early reset boot before radio startup.
 * Restores flash-backed Wi-Fi settings and verifies a fresh driver init. */
bool real_radio_reset_driver(void);

/* All station observations retain the owner identity copied at dispatch. */
typedef struct { uint64_t epoch, ticket; uint32_t prior_generation; uint8_t id[16]; } real_station_token_t;
typedef struct { uint8_t mode, ssid_len, secret_len, ssid[32], secret[63]; } real_station_config_t;
typedef struct { real_station_token_t token; bool associated, ip_ready, failed, finished, cleanup_ok, maintenance; } real_station_status_t;
/* Both callbacks perform only nonblocking owner CAS/publication. */
typedef enum { REAL_PROMOTION_WAIT, REAL_PROMOTION_INVALID,
               REAL_PROMOTION_CONTENDED, REAL_PROMOTION_ADMITTED } real_promotion_result_t;
bool real_station_publish_validation(real_station_token_t token, uint64_t stable_ms,
    uint64_t started_ms, bool (*publish)(void *), void *arg);
real_promotion_result_t real_station_guard_promotion(real_station_token_t token,
    bool (*admit)(void *), void *arg);
bool real_station_submit(real_station_token_t token, const real_station_config_t *config);
bool real_station_status(real_station_status_t *status);
void real_station_stop(real_station_token_t token);
bool real_station_release(real_station_token_t token);
/* Transfer only the exact live, successfully promoted candidate. */
bool real_station_promote(real_station_token_t token);

/* Maintenance uses only an owner-supplied verified committed record; it has no
 * transaction identity and cannot supply candidate authority. */
bool real_station_submit_committed(const real_station_config_t *config);
void real_station_stop_committed(void);
bool real_station_release_committed(void);
