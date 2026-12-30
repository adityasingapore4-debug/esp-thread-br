#include "wifi_owner_handoff.h"
#include "node_identity.h"
#include <limits.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#if CONFIG_IDF_TARGET_ESP32S3
#include "esp_memory_utils.h"
#include <stddef.h>
#endif
#endif

/* A single atomic word orders reservations, cancellation publication,
 * sticky loss and promotion admission. No additional mutex or waiting
 * operation is used by a callback under the carrier fence. */
_Static_assert(ATOMIC_INT_LOCK_FREE == 2 && UINT_MAX >= 0xffffffffu,
               "owner handoff requires lock-free 32-bit unsigned atomics");
#if defined(ESP_PLATFORM) && CONFIG_IDF_TARGET_ESP32S3
/* S32C1I cannot address PSRAM. The owner TU uses native C11 atomics
 * even when IDF disables them globally for the PSRAM workaround.
 * Validate before dereferencing/initializing the caller's object.
 * All accesses to control remain in this TU for its entire lifetime. */
_Static_assert(sizeof(atomic_uint) == 4u && _Alignof(atomic_uint) >= 4u,
               "S3 control word must be aligned and exactly 32 bits");
static bool owner_control_in_dram(const wifi_owner_handoff_t *o)
{
    const uintptr_t base = (uintptr_t)o;
    if (!base || base % _Alignof(wifi_owner_handoff_t)) return false;
    const uintptr_t start = base + offsetof(wifi_owner_handoff_t, control);
    if (start < base || start % _Alignof(atomic_uint) ||
        start > UINTPTR_MAX - (sizeof(atomic_uint) - 1u)) return false;
    const uintptr_t end = start + sizeof(atomic_uint) - 1u;
    return esp_ptr_in_dram((const void *)start) &&
           esp_ptr_in_dram((const void *)end);
}
#endif
enum {
    SLOT_MASK = 7u, VACANT = 0u, FILLING = 1u, READY = 2u, ACTIVE = 3u,
    STARTING = 4u, CLEARING = 5u,
    EVENT_FILLING = 8u, EVENT_READY = 16u, EVENT_MASK = 24u,
    PROMOTED = 32u, CLOSED = 64u, LOSS_PENDING = 128u, LOSS_DONE = 256u,
    OWNER_ACTION = 512u,
    /* Owner-only admission fence, not the irreversible promotion marker. */
    OWNER_TURN = 2048u
#ifdef UN_ADR091_COMMAND_QUALIFICATION
    , LOCAL_EVENT = 1024u
#endif
};

static unsigned state(const wifi_owner_handoff_t *o)
{
    return atomic_load_explicit(&o->control, memory_order_acquire);
}
unsigned wifi_owner_control_snapshot(const wifi_owner_handoff_t *o)
{ return o ? state(o) : 0u; }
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
           b->installation_lifetime && local_session_window_valid(b->local_lifetime,
               b->local_created_ms, b->local_deadline_ms);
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
#if defined(ESP_PLATFORM) && CONFIG_IDF_TARGET_ESP32S3
    if (!owner_control_in_dram(o)) return false;
#endif
    if (!o || !tx || !r || !r->initialized || !r->hooks.now_ms ||
        tx->store.ctx != r || tx->state != WIFI_TX_IDLE ||
        !tx->previous_loaded || r->state != WIFI_REC_IDLE ||
        r->restarting || r->restart_required || r->boot_ready ||
        !wifi_recovery_status(r).quiescent) return false;
    /* Runtime activation permanently closes the boot-only synchronous load. */
    if (!r->boot_sealed && !wifi_recovery_seal_boot(r)) return false;
    /* First initialization only; never reset a referenced object. */
    memset(o, 0, sizeof(*o));
    o->tx = tx; o->recovery = r;
    atomic_init(&o->control, VACANT);
    return true;
}

void wifi_owner_set_promotion_guard(wifi_owner_handoff_t *o, wifi_promotion_guard_t guard)
{ if (o) o->promotion_guard = guard; }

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
        a.local_lifetime == b.local_lifetime &&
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
        (s & (EVENT_MASK | CLOSED | OWNER_ACTION | LOSS_PENDING | OWNER_TURN)) ||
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
static bool promotion_cas(void *argument)
{
    return exchange(argument, ACTIVE | OWNER_TURN,
                    ACTIVE | OWNER_TURN | PROMOTED);
}
typedef struct {
    wifi_owner_handoff_t *owner;
    wifi_promotion_result_t result;
} promotion_attempt_t;
static bool mark_promotion(ble_carrier_lifetime_t binding, void *argument)
{
    (void)binding;
    promotion_attempt_t *attempt = argument;
    wifi_owner_handoff_t *o = attempt->owner;
    /* The original CAS is still the sole irreversible linearization point.
     * The real-radio guard holds its evidence lock only around this CAS. */
    attempt->result = o->promotion_guard ?
        o->promotion_guard(&o->token, promotion_cas, o) :
        (promotion_cas(o) ? WIFI_PROMOTION_ADMITTED : WIFI_PROMOTION_CONTENDED);
    return attempt->result == WIFI_PROMOTION_ADMITTED;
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
#ifdef UN_ADR091_COMMAND_QUALIFICATION
        /* Admin was already consumed at publication. A dispatched scan
         * retains radio exclusion even during timeout/loss cancellation. */
        if (o->scan.running) {
            out->result = WIFI_START_BUSY;
            goto discard;
        }
#endif
        out->result = wifi_recovery_start_result(o->recovery, o->tx, &o->pending, true);
        if (out->result == WIFI_START_ACCEPTED) {
            o->binding = o->pending_binding;
            o->binding_valid = true;
            o->promotion_waiting = false;
            o->promotion_wait_ms = 0u;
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

#ifdef UN_ADR091_COMMAND_QUALIFICATION
typedef struct {
    wifi_owner_handoff_t *owner;
    wifi_owner_local_request_t request;
    bool busy;
} local_publication_t;

static bool publish_local(ble_carrier_lifetime_t binding, void *arg)
{
    local_publication_t *p = arg;
    wifi_owner_handoff_t *o = p->owner;
    unsigned s = state(o);
    unsigned slot = s & SLOT_MASK;
    if ((slot != VACANT && slot != ACTIVE) ||
        (s & (EVENT_MASK | CLOSED | OWNER_ACTION | LOSS_PENDING | OWNER_TURN)) ||
        ((s & LOSS_DONE) && p->request.operation != 1u) ||
        !exchange(o, s, s | EVENT_FILLING)) {
        p->busy = true;
        return false;
    }
    /* The reservation is ordered with promotion and loss under the same
     * exact carrier guard. Only bounded secret-free metadata is copied. */
    p->request.binding = binding;
    o->local_request = p->request;
    atomic_fetch_add_explicit(&o->control,
        EVENT_READY - EVENT_FILLING + LOCAL_EVENT, memory_order_release);
    return true;
}

bool wifi_owner_submit_local(wifi_owner_handoff_t *o, const control_frame_parsed_t *f,
    operation_context_t *op, ble_carrier_lifetime_t binding, uint32_t ticket)
{
    if (!op) return false;
    op->admission = OPERATION_ADMISSION_STATUS_MALFORMED;
    if (!o || !f || !ticket || !binding_complete(&binding) || !f->payload ||
        f->payload_len > 20u || f->version != CONTROL_FRAME_VERSION ||
        f->command != CMD_GATEWAY_WIFI || f->flags != CONTROL_FLAG_ACK_REQUIRED ||
        f->channel || f->value || f->hop || f->transfer_id ||
        f->logical_payload_length || f->fragment_offset || f->has_automation_provenance ||
        !f->request_id || !f->origin || !f->target ||
        f->target == CONTROL_FRAME_TARGET_MULTICAST || f->target != node_identity_get())
        return false;
    wifi_request_t decoded = {0};
    if (!wifi_request_decode(f->payload, f->payload_len, &decoded) || decoded.op == 3u)
        return false;
    local_publication_t p = {.owner = o, .request = {
        .ticket = ticket, .origin = f->target, .target = f->origin,
        .request_id = f->request_id, .operation = decoded.op}};
    memcpy(p.request.id, decoded.id, sizeof(decoded.id));
    wifi_zero(&decoded, sizeof(decoded));
    bool ok = ble_connection_context_wifi_owner_apply_if_current(
        binding, publish_local, &p) == BLE_WIFI_OWNER_CURRENT;
    op->admission = ok ? OPERATION_ADMISSION_STATUS_ACCEPTED :
        p.busy ? OPERATION_ADMISSION_STATUS_REJECTED_BUSY :
                 OPERATION_ADMISSION_STATUS_AUTHORIZATION_FAILED;
    return ok;
}

static bool scan_same_token(const wifi_owner_handoff_t *o, wifi_owner_scan_token_t t)
{
    return o->scan.running && o->scan.dispatched && t.serial &&
        t.serial == o->scan.serial && t.epoch == o->recovery->epoch;
}
static void scan_forget_result(wifi_owner_scan_t *s)
{
    s->ready = s->failed = false;
    s->length = 0;
    memset(s->body, 0, sizeof(s->body));
}
static void scan_poll(wifi_owner_handoff_t *o)
{
    wifi_owner_scan_t *s = &o->scan;
    if (!s->running && !s->ready && !s->failed) return;
    uint64_t t = now(o);
    bool closed = (state(o) & CLOSED) != 0u;
    ble_wifi_owner_observation_t current =
        ble_connection_context_wifi_owner_apply_if_current(s->binding, NULL, NULL);
    bool lost = closed || current == BLE_WIFI_OWNER_LOST;
    if (lost || ((s->ready || s->failed) &&
                 (t < s->completed_ms || t - s->completed_ms >= 30000u)))
        scan_forget_result(s);
    if (s->running && (lost || t < s->started_ms || t - s->started_ms >= 10000u)) {
        s->abort = true;
        if (!s->dispatched) {
            s->running = s->abort = false;
            s->failed = !lost;
            s->completed_ms = t;
        }
    }
}
bool wifi_owner_scan_job(wifi_owner_handoff_t *o, wifi_owner_scan_token_t *out)
{
    if (!o || !out) return false;
    scan_poll(o);
    wifi_owner_scan_t *s = &o->scan;
    if (!s->running || s->dispatched || s->abort ||
        (state(o) & CLOSED) ||
        ble_connection_context_wifi_owner_apply_if_current(s->binding,NULL,NULL) !=
            BLE_WIFI_OWNER_CURRENT) return false;
    s->dispatched = true;
    *out = (wifi_owner_scan_token_t){o->recovery->epoch, s->serial};
    return true;
}
bool wifi_owner_scan_abort_requested(wifi_owner_handoff_t *o, wifi_owner_scan_token_t t)
{
    if (!o || !scan_same_token(o,t)) return false;
    scan_poll(o);
    return o->scan.abort;
}
bool wifi_owner_scan_complete(wifi_owner_handoff_t *o, wifi_owner_scan_token_t token,
    bool success, const wifi_scan_entry_t *entries, size_t count, bool truncated)
{
    if (!o || !scan_same_token(o,token)) return false;
    scan_poll(o);
    wifi_owner_scan_t *s = &o->scan;
    uint64_t t = now(o);
    /* Completion means backend quiescence, even on failure/abort. A stale
     * token cannot release the current scan exclusion. */
    bool usable = !s->abort && success && count <= 8u && (!count || entries) &&
        t >= s->started_ms && t - s->started_ms < 10000u &&
        !(state(o) & CLOSED);
    scan_forget_result(s);
    if (usable) {
        wifi_response_t r = {.op = 2u, .phase = count ? 0u : 2u};
        r.u.scan.count = (uint8_t)count;
        r.u.scan.truncated = truncated ? 1u : 0u;
        if (count) memcpy(r.u.scan.entries, entries, count * sizeof(*entries));
        size_t length = 0;
        if (wifi_response_encode(&r,s->body,sizeof(s->body),&length)) {
            s->length = (uint16_t)length;
            s->ready = true;
        }
    }
    s->running = s->dispatched = s->abort = false;
    s->failed = !s->ready;
    s->completed_ms = t;
    scan_poll(o); /* never retain results for a confirmed lost binding */
    return true;
}

static void local_finish(wifi_owner_local_reply_t *out,
    operation_admission_status_t admission, operation_service_status_t service)
{
    operation_context_t op;
    operation_context_init(&op);
    op.admission = admission;
    op.service = service;
    if (!operation_context_normalize_result(&op,
            admission == OPERATION_ADMISSION_STATUS_ACCEPTED ?
            OPERATION_RESULT_AUTHORITY_SERVICE : OPERATION_RESULT_AUTHORITY_ADMISSION,
            &out->result)) {
        (void)ble_connection_context_wifi_response_clear(out->ticket);
        memset(out,0,sizeof(*out));
    }
}
static bool local_encode(wifi_owner_local_reply_t *out, const wifi_response_t *r)
{
    size_t n = 0;
    if (!wifi_response_encode(r,out->body,sizeof(out->body),&n)) return false;
    out->body_length = (uint16_t)n;
    return true;
}
static bool status_project(const wifi_owner_handoff_t *o, wifi_response_t *r)
{
    const wifi_tx_t *tx = o->tx;
    if (!tx->previous_loaded || tx->boundary_unresolved ||
        o->recovery->restarting || o->recovery->restart_required ||
        o->recovery->state == WIFI_REC_OUTCOME_UNKNOWN ||
        o->recovery->state == WIFI_REC_RECOVERY_REQUIRED ||
        o->recovery->state == WIFI_REC_RESTART_REQUIRED) return false;
    *r = (wifi_response_t){.op = 1u};
    r->u.status.generation = tx->generation;
    if (tx->generation) {
        r->u.status.flags = 1u;
        r->u.status.mode = tx->previous.mode;
        r->u.status.ssid_len = tx->previous.ssid_len;
        if (r->u.status.ssid_len > WIFI_SSID_MAX) return false;
        memcpy(r->u.status.ssid,tx->previous.ssid,r->u.status.ssid_len);
        r->u.status.state = 1u;
    }
    /* Only the owner-maintained committed reservation may supply connectivity. */
    if (tx->generation && terminal(tx->state)) {
        if (o->committed_radio_state >= 2u && o->committed_radio_state <= 4u)
            r->u.status.state = o->committed_radio_state;
        if (o->committed_radio_state == 3u) r->u.status.flags |= 2u;
        if (o->committed_radio_state == 4u) r->u.status.flags |= 6u;
    }
    if (tx->state == WIFI_TX_ROLLBACK) r->u.status.state = 6u;
    else if (!terminal(tx->state)) r->u.status.state = 2u;
    else if (tx->state == WIFI_TX_FAILED && o->committed_radio_state < 3u) r->u.status.state = 5u;
    return true;
}
static void execute_scan(wifi_owner_handoff_t *o, const wifi_owner_local_request_t *q,
                         wifi_owner_local_reply_t *out)
{
    wifi_owner_scan_t *s = &o->scan;
    scan_poll(o);
    if ((state(o) & CLOSED) || !terminal(o->tx->state) || o->recovery->restarting ||
        o->recovery->restart_required || !wifi_recovery_status(o->recovery).quiescent ||
        o->tx->boundary_unresolved || (s->running &&
        (s->abort || !same_binding(s->binding,q->binding)))) {
        local_finish(out,OPERATION_ADMISSION_STATUS_REJECTED_BUSY,0);
        return;
    }
    if ((s->ready || s->failed) && !same_binding(s->binding,q->binding))
        scan_forget_result(s);
    if (s->ready) {
        memcpy(out->body,s->body,s->length);
        out->body_length = s->length;
    } else if (s->failed) {
        scan_forget_result(s);
        local_finish(out,OPERATION_ADMISSION_STATUS_ACCEPTED,
                     OPERATION_SERVICE_STATUS_INTERNAL_FAILURE);
        return;
    } else {
        if (!s->running) {
            if (s->serial == UINT64_MAX) {
                local_finish(out,OPERATION_ADMISSION_STATUS_ACCEPTED,
                             OPERATION_SERVICE_STATUS_CAPACITY_EXCEEDED);
                return;
            }
            ++s->serial;
            s->binding = q->binding;
            s->started_ms = now(o);
            s->running = true;
            s->dispatched = s->abort = false;
        }
        wifi_response_t pending = {.op = 2u, .phase = 1u};
        if (!local_encode(out,&pending)) {
            local_finish(out,OPERATION_ADMISSION_STATUS_ACCEPTED,
                         OPERATION_SERVICE_STATUS_INTERNAL_FAILURE);
            return;
        }
    }
    local_finish(out,OPERATION_ADMISSION_STATUS_ACCEPTED,OPERATION_SERVICE_STATUS_SUCCESS);
}

static wifi_owner_step_t deliver_local(wifi_owner_handoff_t *o, wifi_owner_local_reply_t *out)
{
    if (!out) return WIFI_OWNER_STEP_BLOCKED;
    uint64_t t = now(o);
    if (t < o->tx->last_ms) return WIFI_OWNER_STEP_BLOCKED;
    wifi_owner_local_request_t q = o->local_request;
    *out = (wifi_owner_local_reply_t){.ticket = q.ticket, .origin = q.origin,
        .target = q.target, .request_id = q.request_id, .operation = q.operation};
    /* Keep the event reservation until the owner has finished execution.
     * A later event/Apply cannot bypass the cancellation or replace its
     * transaction, even if a close/loss arrives during this step. */
    bool same = o->binding_valid && same_binding(q.binding,o->binding) &&
        !o->tx->carrier_lost && o->tx->state != WIFI_TX_IDLE &&
        memcmp(q.id,o->tx->id,sizeof(q.id)) == 0;
    wifi_response_t r;
    if ((q.operation == 4u || q.operation == 5u) && !same) {
        local_finish(out,OPERATION_ADMISSION_STATUS_ACCEPTED,OPERATION_SERVICE_STATUS_NOT_FOUND);
    } else if (q.operation != 5u &&
        ble_connection_context_wifi_owner_apply_if_current(q.binding,NULL,NULL) != BLE_WIFI_OWNER_CURRENT) {
        local_finish(out,OPERATION_ADMISSION_STATUS_AUTHORIZATION_FAILED,0);
    } else if (q.operation == 2u) {
        execute_scan(o,&q,out);
    } else {
        bool ok = false;
        if (q.operation == 1u) ok = status_project(o,&r);
        else {
            /* Cancellation was admitted at the guarded event reservation.
             * Do not recheck freshness and reverse a winning cancel after
             * a later loss. Same-binding/ID is checked on the sole owner. */
            if (q.operation == 5u && !terminal(o->tx->state) &&
                o->tx->state != WIFI_TX_ROLLBACK)
                (void)wifi_tx_event(o->tx,WIFI_EVENT_CANCEL,t);
            ok = wifi_tx_project(o->tx,q.operation,&r);
        }
        local_finish(out,OPERATION_ADMISSION_STATUS_ACCEPTED,
            ok && local_encode(out,&r) ? OPERATION_SERVICE_STATUS_SUCCESS :
                                          OPERATION_SERVICE_STATUS_INTERNAL_FAILURE);
    }
    memset(&o->local_request,0,sizeof(o->local_request));
    atomic_fetch_and_explicit(&o->control,~(EVENT_READY | LOCAL_EVENT),memory_order_release);
    return WIFI_OWNER_STEP_LOCAL;
}
#endif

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

bool wifi_owner_handoff_fence_for_reset(wifi_owner_handoff_t *o)
{
    if (!o || !o->tx || !o->recovery || !(state(o) & CLOSED)) return false;
    unsigned s=state(o);
    if ((s & SLOT_MASK)==FILLING || (s & SLOT_MASK)==STARTING ||
        (s & SLOT_MASK)==CLEARING || (s & EVENT_FILLING) ||
        (s & OWNER_ACTION)) return false;
    if (!wifi_recovery_fence_for_reset(o->recovery,o->tx)) return false;
    clear_pending(o);
    memset(&o->pending_binding,0,sizeof(o->pending_binding));
#ifdef UN_ADR091_COMMAND_QUALIFICATION
    wifi_zero(&o->local_request,sizeof(o->local_request));
    wifi_zero(&o->scan,sizeof(o->scan));
#endif
    wifi_zero(&o->event,sizeof(o->event));
    wifi_zero(&o->binding,sizeof(o->binding));
    wifi_zero(&o->token,sizeof(o->token));
    o->binding_valid=false;
    atomic_store_explicit(&o->control,CLOSED,memory_order_release);
    o->shutdown_complete=true;
    return true;
}

static wifi_owner_step_t shutdown_step(wifi_owner_handoff_t *o)
{
    if (o->shutdown_complete) return WIFI_OWNER_STEP_SHUTDOWN;
#ifdef UN_ADR091_COMMAND_QUALIFICATION
    scan_poll(o);
    if (o->scan.running) return WIFI_OWNER_STEP_BLOCKED;
#endif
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

/* One existing reservation may precede the owner's turn. Fence new
 * reservations before inspecting the slot, so a stream of producers cannot
 * fill every gap between owner steps. Only the owner sets/clears this bit.
 * A producer that already owns EVENT_FILLING can still finish or reject;
 * publish_cancel intentionally does not reject OWNER_TURN. */
static bool needs_owner_turn(const wifi_owner_handoff_t *o)
{
    return o->tx->state == WIFI_TX_VALIDATED ||
           o->tx->state == WIFI_TX_COMMITTING ||
           (o->tx->state == WIFI_TX_ROLLBACK && !wifi_tx_rollback_ready(o->tx)) ||
           terminal(o->tx->state);
}
static void release_owner_turn(wifi_owner_handoff_t *o)
{
    atomic_fetch_and_explicit(&o->control, ~OWNER_TURN, memory_order_release);
}
static wifi_owner_step_t after_event(wifi_owner_handoff_t *o, wifi_owner_step_t result)
{
    /* If the earlier event changed the disposition to rollback or another
     * radio-driven state, reopen admission for its necessary completion.
     * Otherwise retain the turn across calls until the owner gets service. */
    if (!needs_owner_turn(o)) release_owner_turn(o);
    return result;
}

static wifi_owner_step_t owner_step(wifi_owner_handoff_t *o, wifi_owner_apply_result_t *out
#ifdef UN_ADR091_COMMAND_QUALIFICATION
    , wifi_owner_local_reply_t *local
#endif
    )
{
    if (!o) return WIFI_OWNER_STEP_BLOCKED;
#ifdef UN_ADR091_COMMAND_QUALIFICATION
    scan_poll(o);
#endif
    unsigned s = state(o);
    if ((s & SLOT_MASK) == FILLING || (s & SLOT_MASK) == STARTING ||
        (s & SLOT_MASK) == CLEARING) return WIFI_OWNER_STEP_BLOCKED;
    if ((s & SLOT_MASK) == READY) return accept_apply(o, out);
    if (o->shutdown_complete) return WIFI_OWNER_STEP_SHUTDOWN;

    if ((s & SLOT_MASK) == ACTIVE && needs_owner_turn(o))
        atomic_fetch_or_explicit(&o->control, OWNER_TURN, memory_order_acq_rel);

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
    if (s & EVENT_READY) {
#ifdef UN_ADR091_COMMAND_QUALIFICATION
        if (s & LOCAL_EVENT) return after_event(o,deliver_local(o,local));
#endif
        return after_event(o,deliver_event(o));
    }
    if (s & LOSS_PENDING) {
        wifi_owner_step_t result = deliver_loss(o);
        /* Sticky loss is already independent of admission capacity. Once
         * processed, let rollback completion reserve if required. */
        if (result == WIFI_OWNER_STEP_LOSS) release_owner_turn(o);
        return result;
    }
    if (s & CLOSED) return shutdown_step(o);
    if ((s & SLOT_MASK) != ACTIVE) return WIFI_OWNER_STEP_IDLE;

    if (terminal(o->tx->state)) {
        if (!exchange(o, s, CLEARING)) return WIFI_OWNER_STEP_BLOCKED;
        release_slot(o, CLEARING);
        return WIFI_OWNER_STEP_IDLE;
    }
    if (o->tx->state == WIFI_TX_VALIDATED && !(s & PROMOTED)) {
        uint64_t t = now(o);
        if (t < o->tx->last_ms) {
            release_owner_turn(o);
            return WIFI_OWNER_STEP_BLOCKED;
        }
        if (!o->promotion_waiting) {
            o->promotion_waiting = true;
            o->promotion_wait_ms = t;
        }
        promotion_attempt_t attempt = {.owner=o, .result=WIFI_PROMOTION_WAIT};
        /* Bounded evidence/admission wait, not a storage timeout. */
        bool expired = o->promotion_guard && t >= o->promotion_wait_ms &&
                       t-o->promotion_wait_ms >= 2000u;
        ble_wifi_owner_observation_t result = BLE_WIFI_OWNER_UNAVAILABLE;
        if (!expired)
            result = ble_connection_context_wifi_owner_apply_if_current(
                o->binding, mark_promotion, &attempt);
        if (result == BLE_WIFI_OWNER_LOST) latch_loss(o);
        if (attempt.result != WIFI_PROMOTION_ADMITTED) {
            /* OWNER_TURN excludes ordinary events. Reserve failure on the
             * same atomic word without bypassing earlier events/loss/close. */
            if (result != BLE_WIFI_OWNER_LOST &&
                (expired || attempt.result == WIFI_PROMOTION_INVALID) &&
                exchange(o, ACTIVE | OWNER_TURN, ACTIVE | OWNER_TURN | OWNER_ACTION)) {
                (void)wifi_tx_event(o->tx, WIFI_EVENT_LINK_LOST, t);
                atomic_fetch_and_explicit(&o->control, ~(OWNER_ACTION | OWNER_TURN), memory_order_release);
                return WIFI_OWNER_STEP_EVENT;
            }
            release_owner_turn(o);
            return WIFI_OWNER_STEP_BLOCKED;
        }
        /* Same owner, no event dispatch between marker and FSM transition.
         * A later producer may queue, but cannot undo this promotion. */
        (void)wifi_tx_event(o->tx, WIFI_EVENT_PROMOTION_ADMIT, t);
        release_owner_turn(o);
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
    atomic_fetch_and_explicit(&o->control, ~(OWNER_ACTION | OWNER_TURN), memory_order_release);
    return delivered ? WIFI_OWNER_STEP_RECOVERY : WIFI_OWNER_STEP_IDLE;
}


wifi_owner_step_t wifi_owner_handoff_step(wifi_owner_handoff_t *o, wifi_owner_apply_result_t *out)
{
    return owner_step(o,out
#ifdef UN_ADR091_COMMAND_QUALIFICATION
        , NULL
#endif
    );
}
#ifdef UN_ADR091_COMMAND_QUALIFICATION
wifi_owner_step_t wifi_owner_handoff_step_with_local(wifi_owner_handoff_t *o,
    wifi_owner_apply_result_t *out, wifi_owner_local_reply_t *local)
{
    return owner_step(o,out,local);
}
#endif
