#ifndef WIFI_COMMAND_QUALIFICATION_H
#define WIFI_COMMAND_QUALIFICATION_H
#ifndef UN_ADR091_COMMAND_QUALIFICATION
#error "Inert ADR-091 qualification composition only; not production registration"
#endif
#include "wifi_owner_handoff.h"

/* Copied, secret-free, single logical response. The reply ticket is never
 * serialized. Caller owns its lifetime; transfer only once to a serialized
 * terminal BLE executor or discard it. No producer or owner retains it. */
typedef struct {
    uint32_t ticket;
    uint16_t origin, target, request_id;
    operation_result_t result;
    uint16_t body_length;
    uint8_t body[28];
} wifi_qualification_reply_t;

typedef enum {
    WIFI_QUALIFICATION_REJECTED,
    WIFI_QUALIFICATION_QUEUED,
    WIFI_QUALIFICATION_REPLY_READY,
} wifi_qualification_submit_t;

/* Explicit test composition; not installed in GATT/command dispatch. Only
 * Apply is wired in this slice. Caller uses fixed synthetic credentials. */
wifi_qualification_submit_t wifi_qualification_apply(wifi_owner_handoff_t *,
    uint16_t conn_handle, uint8_t *frame, uint16_t frame_len,
    wifi_qualification_reply_t *immediate);

/* Owner only; returns a copied reply immediately after actual owner
 * acceptance/rejection, before another owner step can change projection.
 * Non-Apply steps leave reply empty. No response send on Gateway owner. */
wifi_owner_step_t wifi_qualification_step(wifi_owner_handoff_t *,
    wifi_qualification_reply_t *reply);

/* Terminal executor only, outside all owner locks. For target integration,
 * the executor must be serialized with GAP and physical GATT notify; this
 * composition does not install that executor or a real BLE adapter. */
bool wifi_qualification_reply_submit(wifi_qualification_reply_t *);
void wifi_qualification_reply_discard(wifi_qualification_reply_t *);
#endif
