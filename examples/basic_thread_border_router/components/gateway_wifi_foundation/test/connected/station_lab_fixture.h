#pragma once
#include <stdint.h>
/* Development-only debugger mailbox. Write fields with ready=0, then set
 * ready=0x534c4142 last. Worker copies and wipes it. Use disposable credentials;
 * debugger/client transcript and shell history must not record secret bytes. */
typedef struct {
    uint32_t ready;
    uint8_t ssid_len, password_len, auth_mode;
    uint8_t ssid[32], password[63];
} station_lab_mailbox_t;
extern volatile station_lab_mailbox_t g_station_lab_mailbox;
