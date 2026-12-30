#ifndef GATEWAY_WIFI_OWNER_HANDOFF_H
#define GATEWAY_WIFI_OWNER_HANDOFF_H

#include "wifi_recovery.h"
#include "auth_command_handler.h"
#include "ble_connection_context.h"
#include <stdatomic.h>

/* Unregistered integration seam. One existing Gateway owner exclusively
 * drives tx/recovery, step(), token() and job dispatch; producers only use
 * submit_apply/post_event/post_cancel/close. No task, wire registration,
 * radio or NVS activation here. Keep the object, tx and recovery alive
 * until all producers and workers have been joined. Init once, before use.
 * On ESP32-S3 the entire aligned control word must reside in internal DRAM;
 * init rejects incompatible addresses before writing the object. Use
 * static internal DRAM or allocate with MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT
 * (ordinary malloc can select PSRAM). Honor init failure: do not call any
 * other API on a rejected object. Never copy/move a live owner or access
 * its control word outside wifi_owner_handoff.c. For S3 with the IDF
 * PSRAM atomic workaround, compile that TU alone with native atomics;
 * preserve the SDK workaround everywhere else and do not mix accessors.
 * The trusted future BLE dispatcher must supply actual local BLE provenance;
 * these internal APIs are not externally callable authorization endpoints. */
typedef struct {
    uint64_t epoch, ticket;
    uint32_t prior_generation;
    uint8_t id[16];
} wifi_owner_token_t;

typedef struct {
    wifi_owner_token_t token;
    wifi_event_t event;
} wifi_owner_event_t;

/* Initialization-only real-radio guard. Called under the existing carrier
 * guard; admit performs only the native owner CAS, never storage. */
typedef enum { WIFI_PROMOTION_WAIT, WIFI_PROMOTION_INVALID,
    WIFI_PROMOTION_CONTENDED, WIFI_PROMOTION_ADMITTED } wifi_promotion_result_t;
typedef wifi_promotion_result_t (*wifi_promotion_guard_t)(
    const wifi_owner_token_t *, bool (*admit)(void *), void *);

#ifdef UN_ADR091_COMMAND_QUALIFICATION
#define WIFI_QUALIFICATION_BODY_MAX 296u
typedef struct {
    uint32_t ticket;
    uint16_t origin, target, request_id;
    operation_result_t result;
    uint16_t body_length;
    uint8_t operation, body[WIFI_QUALIFICATION_BODY_MAX];
} wifi_owner_local_reply_t;
typedef struct {
    ble_carrier_lifetime_t binding;
    uint32_t ticket;
    uint16_t origin, target, request_id;
    uint8_t operation, id[16];
} wifi_owner_local_request_t;
typedef struct { uint64_t epoch, serial; } wifi_owner_scan_token_t;
/* Owner-only state. An abort retains exclusion until the dispatched radio
 * job is definitively quiescent. No backend call inside carrier gates. */
typedef struct {
    ble_carrier_lifetime_t binding;
    uint64_t serial, started_ms, completed_ms;
    bool running, dispatched, abort, ready, failed;
    uint16_t length;
    uint8_t body[WIFI_QUALIFICATION_BODY_MAX];
} wifi_owner_scan_t;
#endif

typedef struct {
    wifi_tx_t *tx;
    wifi_recovery_t *recovery;
    atomic_uint control;
    wifi_promotion_guard_t promotion_guard;
    uint64_t promotion_wait_ms;
    bool promotion_waiting;
    /* Producer writes only while reserved; owner reads after release.
     * The pending request is zeroed before slot reuse. */
    wifi_request_t pending;
    ble_carrier_lifetime_t pending_binding;
    uint16_t pending_request_id, pending_origin, pending_target;
#ifdef UN_ADR091_COMMAND_QUALIFICATION
    uint32_t pending_reply_ticket;
    wifi_owner_local_request_t local_request;
    wifi_owner_scan_t scan;
    /* Owner-only snapshot of verified committed maintenance, never candidate. */
    uint8_t committed_radio_state;
#endif
    /* Immutable during ACTIVE, including event producer reservations. */
    ble_carrier_lifetime_t binding;
    wifi_owner_token_t token;
    bool binding_valid;
    wifi_owner_event_t event;
    bool restart_requested, shutdown_complete;
} wifi_owner_handoff_t;

typedef enum {
    WIFI_OWNER_STEP_IDLE,
    WIFI_OWNER_STEP_APPLY,
    WIFI_OWNER_STEP_EVENT,
    WIFI_OWNER_STEP_LOSS,
    WIFI_OWNER_STEP_PROMOTION,
    WIFI_OWNER_STEP_RECOVERY,
    WIFI_OWNER_STEP_SHUTDOWN,
    WIFI_OWNER_STEP_BLOCKED,
#ifdef UN_ADR091_COMMAND_QUALIFICATION
    WIFI_OWNER_STEP_LOCAL,
#endif
} wifi_owner_step_t;

typedef struct {
    uint16_t request_id, origin, target;
    ble_carrier_lifetime_t binding;
    wifi_start_result_t result;
#ifdef UN_ADR091_COMMAND_QUALIFICATION
    uint32_t reply_ticket;
#endif
} wifi_owner_apply_result_t;

bool wifi_owner_handoff_init(wifi_owner_handoff_t *, wifi_tx_t *, wifi_recovery_t *);
void wifi_owner_set_promotion_guard(wifi_owner_handoff_t *, wifi_promotion_guard_t);
unsigned wifi_owner_control_snapshot(const wifi_owner_handoff_t *);
/* True means immutable Apply is queued, NOT that the owner accepted it.
 * Canonical authorization is attempted even if the slot is busy; only its
 * guarded callback can reserve the slot. No raw payload retained. */
bool wifi_owner_submit_apply(wifi_owner_handoff_t *, const control_frame_parsed_t *,
                             const command_auth_carrier_t *, operation_context_t *);
#ifdef UN_ADR091_COMMAND_QUALIFICATION
/* The reply reservation belongs to the exact ingress Local binding. A
 * successful canonical grant on a replacement binding cannot publish here. */
bool wifi_owner_submit_apply_with_reply(wifi_owner_handoff_t *,
    const control_frame_parsed_t *, const command_auth_carrier_t *,
    operation_context_t *, ble_carrier_lifetime_t, uint32_t reply_ticket);
/* Current Local only; copies secret-free metadata under the exact guard.
 * The same ordered event slot is used for all four non-Apply operations. */
bool wifi_owner_submit_local(wifi_owner_handoff_t *, const control_frame_parsed_t *,
    operation_context_t *, ble_carrier_lifetime_t, uint32_t reply_ticket);
wifi_owner_step_t wifi_owner_handoff_step_with_local(wifi_owner_handoff_t *,
    wifi_owner_apply_result_t *, wifi_owner_local_reply_t *);
/* Owner-only dispatch. A returned job must eventually complete, even if
 * dispatch fails. When abort is requested, report completion only after
 * the radio worker is quiescent; late/duplicate tokens cannot mutate cache. */
bool wifi_owner_scan_job(wifi_owner_handoff_t *, wifi_owner_scan_token_t *);
bool wifi_owner_scan_abort_requested(wifi_owner_handoff_t *, wifi_owner_scan_token_t);
bool wifi_owner_scan_complete(wifi_owner_handoff_t *, wifi_owner_scan_token_t,
    bool success, const wifi_scan_entry_t *, size_t count, bool truncated);
#endif
/* Owner-only immutable identity for radio/rollback work. Never derive a late
 * callback identity from the presently active transaction. */
bool wifi_owner_active_token(const wifi_owner_handoff_t *, wifi_owner_token_t *);
/* One bounded ordered ordinary event slot: false means NOT admitted and
 * requires caller retry/backpressure, never silent loss. Carrier loss is
 * separately sticky, independent of slot capacity. No synthetic authority. */
bool wifi_owner_post_event(wifi_owner_handoff_t *, const wifi_owner_token_t *,
                           wifi_event_t);
/* Caller ref and Local handle must be supplied by trusted live BLE ingress.
 * Cancel is admitted only by the original exact binding fence, not the ID. */
bool wifi_owner_post_cancel(wifi_owner_handoff_t *, ble_connection_ref_t,
                            local_session_handle_t, const uint8_t id[16]);
/* Owner-only, bounded step; call on a scheduled cadence even when no event
 * is queued. On entry in ACTIVE VALIDATED/COMMITTING/terminal state the
 * owner fences new reservations, drains at most one earlier reservation,
 * then attempts promotion/recovery/retirement. Loss/close retain priority.
 * This is a step bound conditional on reservation completion, usable clock,
 * current carrier/P2 for promotion, output capacity and owner scheduling;
 * not a wall-clock or backend-completion guarantee. Failed promotion
 * attempts reopen admission. Producers must retry rejected radio events.
 * Always consume an APPLY result (if returned); no ORE here.
 * Existing worker job/completion APIs remain the only storage backend path.
 * Owner must arrange radio work/rollback after observing FSM transitions. */
wifi_owner_step_t wifi_owner_handoff_step(wifi_owner_handoff_t *, wifi_owner_apply_result_t *);
/* Permanently close this instance. Step drains reservations then uses the
 * existing controlled restart fence; successful SHUTDOWN requires verified
 * reboot recovery. External producer/worker join and radio teardown remain
 * the runtime's responsibility, not implied by this status. */
void wifi_owner_handoff_close(wifi_owner_handoff_t *);
/* Owner only, after radio quiescence. Waits for any pre-close producer and
 * the storage worker, then retires all owner/transaction secrets. */
bool wifi_owner_handoff_fence_for_reset(wifi_owner_handoff_t *);
#endif
