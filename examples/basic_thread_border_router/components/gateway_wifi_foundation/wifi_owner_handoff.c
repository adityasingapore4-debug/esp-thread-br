#include "wifi_owner_handoff.h"
#include "node_identity.h"
#include <limits.h>
#include <string.h>

/* A single atomic word orders reservations, cancellation publication,
 * sticky loss and promotion admission. No additional mutex or waiting
 * operation is used by a callback under the carrier fence. */
_Static_assert(ATOMIC_INT_LOCK_FREE == 2 && UINT_MAX >= 0xffffffffu,
               "owner handoff requires lock-free 32-bit unsigned atomics");
enum {
    SLOT_MASK = 7u, VACANT = 0u, FILLING = 1u, READY = 2u, ACTIVE = 3u,
    STARTING = 4u, CLEARING = 5u,
    EVENT_FILLING = 8u, EVENT_READY = 16u, EVENT_MASK = 24u,
    PROMOTED = 32u, CLOSED = 64u, LOSS_PENDING = 128u, LOSS_DONE = 256u,
    OWNER_ACTION = 512u
};

static unsigned state(const wifi_owner_handoff_t *o)
{
    return atomic_load_explicit(&o->control, memory_order_acquire);
}
static bool exchange(wifi_owner_handoff_t *o, unsigned old, unsigned next)
{
    return atomic_compare_exchange_strong_explicit(&o->control, &old, next,
        memory_order_acq_rel, memory_order_acquire);
}
static uint64_t now(const wifi_owner_handoff_t *o)
{
    return o->recovery->hooks.now_ms(o->recovery->hooks.ctx);
}
static bool terminal(wifi_tx_state_t s)
{
    return s == WIFI_TX_COMMITTED || s == WIFI_TX_FAILED ||
           s == WIFI_TX_CANCELLED || s == WIFI_TX_IDLE;
}
static bool same_token(const wifi_owner_token_t *a, const wifi_owner_token_t *b)
{
    return a->epoch == b->epoch && a->ticket == b->ticket &&
           a->prior_generation == b->prior_generation &&
           memcmp(a->id, b->id, sizeof(a->id)) == 0;
}
static bool same_ref(ble_connection_ref_t a, ble_connection_ref_t b)
{
    return a.slot == b.slot && a.generation == b.generation;
}
static bool binding_complete(const ble_carrier_lifetime_t *b)
{
    return b && b->ref.slot && b->ref.generation && b->secure_epoch &&
           b->local_session && b->local_binding_epoch &&
           b->installation_lifetime && b->local_deadline_ms > b->local_created_ms;
}
static void clear_pending(wifi_owner_handoff_t *o)
{
    wifi_zero(&o->pending, sizeof(o->pending));
    memset(&o->pending_binding, 0, sizeof(o->pending_binding));
    o->pending_request_id = 0;
    o->pending_origin = 0;
    o->pending_target = 0;
#ifdef UN_ADR091_COMMAND_QUALIFICATION
    o->pending_reply_ticket = 0;
#endif
}
/* Only the owner changes the slot state to VACANT, except a synchronous
 * producer unwinding its own unpublishable reservation. CLOSED survives. */
static void release_slot(wifi_owner_handoff_t *o, unsigned slot)
{
    clear_pending(o);
    /* No event writer or other slot user can coexist with CLEARING/FILLING.
     * Preserve a concurrent close, discard only this slot's metadata flags. */
    atomic_fetch_and_explicit(&o->control, CLOSED | SLOT_MASK, memory_order_acq_rel);
    atomic_fetch_sub_explicit(&o->control, slot, memory_order_release);
}

bool wifi_owner_handoff_init(wifi_owner_handoff_t *o, wifi_tx_t *tx, wifi_recovery_t *r)
{
    if (!o || !tx || !r || !r->initialized || !r->hooks.now_ms ||
        tx->store.ctx != r || tx->state != WIFI_TX_IDLE ||
        !tx->previous_loaded || r->state != WIFI_REC_IDLE ||
        r->restarting || r->restart_required || r->boot_ready ||
        !wifi_recovery_status(r).quiescent) return false;
    /* First initialization only; never reset a referenced object. */
    memset(o, 0, sizeof(*o));
    o->tx = tx; o->recovery = r;
    atomic_init(&o->control, VACANT);
    return true;
}

typedef struct {
    wifi_owner_handoff_t *owner;
    bool reserved, busy;
#ifdef UN_ADR091_COMMAND_QUALIFICATION
    const ble_carrier_lifetime_t *expected_binding;
    uint32_t reply_ticket;
#endif
} apply_publication_t;
#ifdef UN_ADR091_COMMAND_QUALIFICATION
static bool same_binding(ble_carrier_lifetime_t a, ble_carrier_lifetime_t b)
{
    return same_ref(a.ref, b.ref) && a.secure_epoch == b.secure_epoch &&
        a.local_session == b.local_session && a.local_binding_epoch == b.local_binding_epoch &&
        a.installation_lifetime == b.installation_lifetime &&
        a.local_created_ms == b.local_created_ms && a.local_deadline_ms == b.local_deadline_ms;
}
#endif

static bool publish_apply(const void *metadata, void *argument)
{
    apply_publication_t *p = argument;
    const ble_carrier_lifetime_t *binding = metadata;
    if (!binding_complete(binding)) return false;
#ifdef UN_ADR091_COMMAND_QUALIFICATION
    if (p->expected_binding && !same_binding(*binding, *p->expected_binding))
        return false;
#endif
    if (!exchange(p->owner, VACANT, FILLING)) {
        p->busy = true;
        return false;
    }
    /* Metadata only. The owner cannot see READY until the producer copies
     * the decoded immutable request, outside all authentication fences. */
    p->owner->pending_binding = *binding;
    p->reserved = true;
    return true;
}

static bool submit_apply(wifi_owner_handoff_t *o, const control_frame_parsed_t *f,
                         const command_auth_carrier_t *carrier, operation_context_t *op
#ifdef UN_ADR091_COMMAND_QUALIFICATION
                         , const ble_carrier_lifetime_t *expected_binding, uint32_t reply_ticket
#endif
                         )
{
    if (!op) return false;
    op->admission = OPERATION_ADMISSION_STATUS_MALFORMED;
    if (!o || !f || !f->payload || f->payload_len > 119u ||
        f->version != CONTROL_FRAME_VERSION || f->command != CMD_GATEWAY_WIFI ||
        (f->flags & ~CONTROL_FLAG_ACK_REQUIRED) || f->has_automation_provenance ||
        f->channel || f->value || f->hop || f->transfer_id ||
        f->logical_payload_length || f->fragment_offset || !f->request_id ||
        !f->target || f->target == CONTROL_FRAME_TARGET_MULTICAST ||
        f->target != node_identity_get()) return false;

    /* Bounded private workspace, never a second live candidate. The exact
     * copied bytes are both parsed and supplied to canonical descriptor
     * verification. No asynchronous pointer to the frame or carrier. */
    uint8_t snapshot[119] = {0};
    wifi_request_t request = {0};
    bool queued = false;
    memcpy(snapshot, f->payload, f->payload_len);
    if (!wifi_request_decode(snapshot, f->payload_len, &request) || request.op != 3u)
        goto done;
    admin_operation_request_t auth = {
        .request_id = f->request_id, .command = f->command,
        .channel = f->channel, .value = f->value,
        .business_payload = snapshot, .business_payload_length = f->payload_len,
    };
    apply_publication_t publication = {.owner = o
#ifdef UN_ADR091_COMMAND_QUALIFICATION
        , .expected_binding = expected_binding, .reply_ticket = reply_ticket
#endif
    };
    if (auth_command_authorize_ble_wifi_admin_operation(&auth, carrier, op,
            publish_apply, &publication) && publication.reserved) {
        o->pending = request;
        o->pending_request_id = auth.request_id;
        o->pending_origin = f->origin;
        o->pending_target = f->target;
#ifdef UN_ADR091_COMMAND_QUALIFICATION
        o->pending_reply_ticket = publication.reply_ticket;
#endif
        atomic_fetch_add_explicit(&o->control, READY - FILLING, memory_order_release);
        queued = true;
    } else {
        if (publication.reserved) release_slot(o, FILLING);
        if (publication.busy) op->admission = OPERATION_ADMISSION_STATUS_REJECTED_BUSY;
    }
done:
    wifi_zero(&request, sizeof(request));
    wifi_zero(snapshot, sizeof(snapshot));
    return queued;
}

bool wifi_owner_submit_apply(wifi_owner_handoff_t *o, const control_frame_parsed_t *f,
                             const command_auth_carrier_t *carrier, operation_context_t *op)
{
    return submit_apply(o, f, carrier, op
#ifdef UN_ADR091_COMMAND_QUALIFICATION
        , NULL, 0u
#endif
    );
}
#ifdef UN_ADR091_COMMAND_QUALIFICATION
bool wifi_owner_submit_apply_with_reply(wifi_owner_handoff_t *o,
    const control_frame_parsed_t *f, const command_auth_carrier_t *carrier,
    operation_context_t *op, ble_carrier_lifetime_t binding, uint32_t reply_ticket)
{
    if (!reply_ticket || !binding_complete(&binding)) {
        if (op) op->admission = OPERATION_ADMISSION_STATUS_AUTHORIZATION_FAILED;
        return false;
    }
    return submit_apply(o, f, carrier, op, &binding, reply_ticket);
}
#endif

bool wifi_owner_active_token(const wifi_owner_handoff_t *o, wifi_owner_token_t *out)
{
    if (!o || !out || (state(o) & SLOT_MASK) != ACTIVE) return false;
    *out = o->token;
    return true;
}

/* Reserve freezes the active identity until publication or rejection. A
 * competing owner action cannot retire/reuse it while EVENT_FILLING exists. */
static bool reserve_event(wifi_owner_handoff_t *o, bool rollback)
{
    unsigned s = state(o);
    if ((s & SLOT_MASK) != ACTIVE ||
        (s & (EVENT_MASK | CLOSED | OWNER_ACTION | LOSS_PENDING)) ||
        ((s & LOSS_DONE) && !rollback)) return false;
    return exchange(o, s, s | EVENT_FILLING);
}
static void reject_event(wifi_owner_handoff_t *o)
{
    memset(&o->event, 0, sizeof(o->event));
    atomic_fetch_and_explicit(&o->control, ~EVENT_FILLING, memory_order_release);
}

bool wifi_owner_post_event(wifi_owner_handoff_t *o, const wifi_owner_token_t *token,
                           wifi_event_t event)
{
    bool rollback = event == WIFI_EVENT_ROLLBACK_SUCCESS || event == WIFI_EVENT_ROLLBACK_FAILED;
    if (!o || !token || (!rollback && event != WIFI_EVENT_ASSOCIATED &&
        event != WIFI_EVENT_IP_READY && event != WIFI_EVENT_LINK_LOST &&
        event != WIFI_EVENT_TIMEOUT && event != WIFI_EVENT_STABILITY_COMPLETE))
        return false;
    if (!reserve_event(o, rollback)) return false;
    if (!same_token(token, &o->token)) {
        reject_event(o);
        return false;
    }
    o->event = (wifi_owner_event_t){.token = *token, .event = event};
    /* Ordinary event reservation is its ordering point. Loss or close can
     * latch afterward, but cannot erase the reserved event. */
    atomic_fetch_add_explicit(&o->control, EVENT_READY - EVENT_FILLING, memory_order_release);
    return true;
}

static bool publish_cancel(ble_carrier_lifetime_t binding, void *argument)
{
    (void)binding;
    wifi_owner_handoff_t *o = argument;
    unsigned s = state(o);
    if ((s & SLOT_MASK) != ACTIVE || (s & EVENT_MASK) != EVENT_FILLING ||
        (s & (CLOSED | LOSS_PENDING | LOSS_DONE | OWNER_ACTION))) return false;
    /* Unlike radio work, cancel is admitted only after live caller binding
     * validation. Promotion cannot overtake a reserved cancel. */
    return exchange(o, s, (s & ~EVENT_FILLING) | EVENT_READY);
}

bool wifi_owner_post_cancel(wifi_owner_handoff_t *o, ble_connection_ref_t ref,
                            local_session_handle_t session, const uint8_t id[16])
{
    if (!o || !id || !reserve_event(o, false)) return false;
    if (!same_ref(ref, o->binding.ref) || session != o->binding.local_session ||
        memcmp(id, o->token.id, sizeof(o->token.id)) != 0) {
        reject_event(o);
        return false;
    }
    o->event = (wifi_owner_event_t){.token = o->token, .event = WIFI_EVENT_CANCEL};
    ble_wifi_owner_observation_t result = ble_connection_context_wifi_owner_apply_if_current(
        o->binding, publish_cancel, o);
    if (result == BLE_WIFI_OWNER_CURRENT) return true;
    /* No successful callback means the producer still owns its reservation. */
    reject_event(o);
    return false;
}

static bool mark_start(ble_carrier_lifetime_t binding, void *argument)
{
    (void)binding;
    return exchange(argument, READY, STARTING);
}
static bool mark_promotion(ble_carrier_lifetime_t binding, void *argument)
{
    (void)binding;
    /* CAS excludes every earlier event reservation, close and latched loss.
     * This is the owner promotion-admission linearization point; storage
     * staging happens immediately afterward on the same serialized owner. */
    return exchange(argument, ACTIVE, ACTIVE | PROMOTED);
}

static void latch_loss(wifi_owner_handoff_t *o)
{
    unsigned s = state(o);
    if ((s & SLOT_MASK) == ACTIVE && !(s & (LOSS_PENDING | LOSS_DONE)))
        atomic_fetch_or_explicit(&o->control, LOSS_PENDING, memory_order_acq_rel);
}

/* Owner-only; observe even when an ordinary slot is full. A sticky loss
 * cannot be overwritten by reconnect, and no new ordinary work can reserve
 * ahead of it. An already-reserved event is consumed first. */
static ble_wifi_owner_observation_t observe(wifi_owner_handoff_t *o)
{
    if (!o->binding_valid) return BLE_WIFI_OWNER_UNAVAILABLE;
    ble_wifi_owner_observation_t result = ble_connection_context_wifi_owner_apply_if_current(
        o->binding, NULL, NULL);
    if (result == BLE_WIFI_OWNER_LOST) {
        if ((state(o) & SLOT_MASK) == ACTIVE) latch_loss(o);
        else if (terminal(o->tx->state)) {
            uint64_t t = now(o);
            if (t < o->tx->last_ms) return BLE_WIFI_OWNER_UNAVAILABLE;
            (void)wifi_tx_event(o->tx, WIFI_EVENT_CARRIER_LOST, t);
            if (o->tx->carrier_lost) o->binding_valid = false;
        }
    }
    return result;
}

static wifi_owner_step_t accept_apply(wifi_owner_handoff_t *o, wifi_owner_apply_result_t *out)
{
    if (!out) return WIFI_OWNER_STEP_BLOCKED;
    *out = (wifi_owner_apply_result_t){
        .request_id = o->pending_request_id, .origin = o->pending_origin,
        .target = o->pending_target, .binding = o->pending_binding,
        .result = WIFI_START_UNAVAILABLE,
#ifdef UN_ADR091_COMMAND_QUALIFICATION
        .reply_ticket = o->pending_reply_ticket,
#endif
    };
    /* Clear old terminal-session replay/cache on confirmed loss before
     * accepting a new candidate. An uncertain prior binding cannot authorize
     * cache reuse across a new installation/session. */
    if (o->binding_valid && observe(o) == BLE_WIFI_OWNER_UNAVAILABLE)
        goto discard;
    if (!(state(o) & CLOSED) &&
        ble_connection_context_wifi_owner_apply_if_current(
            o->pending_binding, mark_start, o) == BLE_WIFI_OWNER_CURRENT) {
        out->result = wifi_recovery_start_result(o->recovery, o->tx, &o->pending, true);
        if (out->result == WIFI_START_ACCEPTED) {
            o->binding = o->pending_binding;
            o->binding_valid = true;
            o->token = (wifi_owner_token_t){
                .epoch = wifi_recovery_status(o->recovery).epoch,
                .ticket = o->tx->ticket, .prior_generation = o->tx->generation,
            };
            memcpy(o->token.id, o->tx->id, sizeof(o->token.id));
            clear_pending(o);
            atomic_fetch_sub_explicit(&o->control, STARTING - ACTIVE, memory_order_release);
            return WIFI_OWNER_STEP_APPLY;
        }
    }
discard:
    /* READY/STARTING have a single owner; close is the only concurrent
     * state change. Retire unaccepted plaintext on every rejection. */
    release_slot(o, state(o) & SLOT_MASK);
    return WIFI_OWNER_STEP_APPLY;
}

static wifi_owner_step_t deliver_event(wifi_owner_handoff_t *o)
{
    uint64_t t = now(o);
    /* Clock regression cannot silently discard an admitted event. Retain
     * the reservation until time is usable or explicit recovery is chosen. */
    if (t < o->tx->last_ms) return WIFI_OWNER_STEP_BLOCKED;
    wifi_owner_event_t e = o->event;
    memset(&o->event, 0, sizeof(o->event));
    atomic_fetch_and_explicit(&o->control, ~EVENT_READY, memory_order_release);
    if (!same_token(&e.token, &o->token)) return WIFI_OWNER_STEP_EVENT;
    if (e.event == WIFI_EVENT_ROLLBACK_SUCCESS || e.event == WIFI_EVENT_ROLLBACK_FAILED)
        (void)wifi_tx_complete(o->tx, e.event, e.token.id,
                              e.token.prior_generation, e.token.ticket, t);
    else
        (void)wifi_tx_event(o->tx, e.event, t);
    return WIFI_OWNER_STEP_EVENT;
}

static wifi_owner_step_t deliver_loss(wifi_owner_handoff_t *o)
{
    uint64_t t = now(o);
    if (t < o->tx->last_ms) return WIFI_OWNER_STEP_BLOCKED;
    (void)wifi_tx_event(o->tx, WIFI_EVENT_CARRIER_LOST, t);
    /* The FSM records carrier_lost even if already rolling back and the
     * event has no additional state transition. */
    if (!o->tx->carrier_lost) return WIFI_OWNER_STEP_BLOCKED;
    atomic_fetch_xor_explicit(&o->control, LOSS_PENDING | LOSS_DONE, memory_order_acq_rel);
    return WIFI_OWNER_STEP_LOSS;
}

void wifi_owner_handoff_close(wifi_owner_handoff_t *o)
{
    if (o) atomic_fetch_or_explicit(&o->control, CLOSED, memory_order_acq_rel);
}

static wifi_owner_step_t shutdown_step(wifi_owner_handoff_t *o)
{
    if (o->shutdown_complete) return WIFI_OWNER_STEP_SHUTDOWN;
    if (!o->restart_requested) {
        wifi_recovery_request_restart(o->recovery);
        o->restart_requested = true;
    }
    wifi_recovery_poll(o->recovery);
    if (!wifi_recovery_status(o->recovery).boot_ready) {
        (void)wifi_recovery_retire_transaction(o->recovery, o->tx);
        return WIFI_OWNER_STEP_BLOCKED;
    }
    if (!wifi_tx_event(o->tx, WIFI_EVENT_REBOOT, now(o)))
        return WIFI_OWNER_STEP_BLOCKED;
    o->binding_valid = false;
    memset(&o->binding, 0, sizeof(o->binding));
    memset(&o->token, 0, sizeof(o->token));
    clear_pending(o);
    atomic_store_explicit(&o->control, CLOSED, memory_order_release);
    o->shutdown_complete = true;
    return WIFI_OWNER_STEP_SHUTDOWN;
}

wifi_owner_step_t wifi_owner_handoff_step(wifi_owner_handoff_t *o, wifi_owner_apply_result_t *out)
{
    if (!o) return WIFI_OWNER_STEP_BLOCKED;
    unsigned s = state(o);
    if ((s & SLOT_MASK) == FILLING || (s & SLOT_MASK) == STARTING ||
        (s & SLOT_MASK) == CLEARING) return WIFI_OWNER_STEP_BLOCKED;
    if ((s & SLOT_MASK) == READY) return accept_apply(o, out);
    if (o->shutdown_complete) return WIFI_OWNER_STEP_SHUTDOWN;

    /* Loss is observed independently of ordinary event capacity. Never
     * drop an earlier reservation, but stop later events once loss latches. */
    if (!(s & LOSS_DONE)) (void)observe(o);
    s = state(o);
    /* VACANT may have become FILLING/READY while observing a previous
     * terminal binding. In particular close must not clear a live writer. */
    if ((s & SLOT_MASK) == FILLING || (s & SLOT_MASK) == STARTING ||
        (s & SLOT_MASK) == CLEARING) return WIFI_OWNER_STEP_BLOCKED;
    if ((s & SLOT_MASK) == READY) return accept_apply(o, out);
    if (s & EVENT_FILLING) return WIFI_OWNER_STEP_BLOCKED;
    if (s & EVENT_READY) return deliver_event(o);
    if (s & LOSS_PENDING) return deliver_loss(o);
    if (s & CLOSED) return shutdown_step(o);
    if ((s & SLOT_MASK) != ACTIVE) return WIFI_OWNER_STEP_IDLE;

    if (terminal(o->tx->state)) {
        if (!exchange(o, s, CLEARING)) return WIFI_OWNER_STEP_BLOCKED;
        release_slot(o, CLEARING);
        return WIFI_OWNER_STEP_IDLE;
    }
    if (o->tx->state == WIFI_TX_VALIDATED && !(s & PROMOTED)) {
        uint64_t t = now(o);
        if (t < o->tx->last_ms) return WIFI_OWNER_STEP_BLOCKED;
        ble_wifi_owner_observation_t result = ble_connection_context_wifi_owner_apply_if_current(
            o->binding, mark_promotion, o);
        if (result == BLE_WIFI_OWNER_LOST) latch_loss(o);
        if (result != BLE_WIFI_OWNER_CURRENT) return WIFI_OWNER_STEP_BLOCKED;
        /* Same owner, no event dispatch between marker and FSM transition.
         * A later producer may queue, but cannot undo this promotion. */
        (void)wifi_tx_event(o->tx, WIFI_EVENT_PROMOTION_ADMIT, t);
        return WIFI_OWNER_STEP_PROMOTION;
    }
    /* Poll/deliver storage completion on this owner only. Reserve ordering
     * before calling the backend coordinator so earlier queued events cannot
     * be bypassed. A concurrent producer gets explicit backpressure. */
    if (!exchange(o, s, s | OWNER_ACTION)) return WIFI_OWNER_STEP_BLOCKED;
    wifi_recovery_poll(o->recovery);
    wifi_storage_completion_t completion;
    bool delivered = wifi_recovery_completion(o->recovery, &completion) &&
                     wifi_recovery_deliver(o->recovery, o->tx, &completion);
    atomic_fetch_and_explicit(&o->control, ~OWNER_ACTION, memory_order_release);
    return delivered ? WIFI_OWNER_STEP_RECOVERY : WIFI_OWNER_STEP_IDLE;
}
