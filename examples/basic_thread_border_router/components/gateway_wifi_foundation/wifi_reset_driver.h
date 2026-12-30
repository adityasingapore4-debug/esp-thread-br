#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    void *ctx;
    bool (*init)(void *);
    bool (*stop)(void *);
    bool (*flash_storage)(void *);
    bool (*restore)(void *);
    bool (*deinit)(void *);
    bool (*read_sta)(void *, uint8_t ssid[32], uint8_t password[64]);
} wifi_reset_driver_ops_t;

/* No start/connect. Fresh init uses SDK default flash storage for readback. */
bool wifi_reset_driver_cleanup(const wifi_reset_driver_ops_t *ops, bool active);
