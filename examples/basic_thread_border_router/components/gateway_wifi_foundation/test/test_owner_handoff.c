/* Boundary unit tests only: stub the already-qualified firmware owner APIs.
 * Independent integration must link the actual firmware Auth and BLE fence.
 * Real Gateway transaction, storage and recovery implementations are linked. */
#include "wifi_owner_handoff.h"
#include "node_identity.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    uint8_t slots[2][WIFI_STORE_RECORD_MAX];
    size_t lengths[2];
    uint64_t time;
    unsigned writes, reads;
} disk_t;
typedef struct {
    disk_t disk;
    wifi_storage_t storage;
    wifi_recovery_t recovery;
    wifi_tx_t tx;
    wifi_owner_handoff_t owner;
} fixture_t;

static ble_carrier_lifetime_t current;
static bool grant, lost, unavailable, lose_after_transition;
static unsigned consumed;
static wifi_owner_handoff_t *close_after_publication;

uint16_t node_identity_get(void) { return 0x719cu; }

bool auth_command_authorize_ble_wifi_admin_operation(
    const admin_operation_request_t *r, const command_auth_carrier_t *carrier,
    operation_context_t *op, command_auth_wifi_publish_fn publish, void *context)
{
    op->admission = OPERATION_ADMISSION_STATUS_AUTHORIZATION_FAILED;
    if (!grant || !carrier || lost || unavailable) return false;
    assert(r->command == CMD_GATEWAY_WIFI && r->business_payload_length == 36u);
    grant = false;
    ++consumed;
    if (!publish(&current, context)) return false;
    if (close_after_publication) {
        wifi_owner_handoff_close(close_after_publication);
        assert(wifi_owner_handoff_step(close_after_publication, NULL) ==
               WIFI_OWNER_STEP_BLOCKED);
    }
    op->admission = OPERATION_ADMISSION_STATUS_ACCEPTED;
    return true;
}

ble_wifi_owner_observation_t ble_connection_context_wifi_owner_apply_if_current(
    ble_carrier_lifetime_t b, ble_carrier_transition_fn transition, void *context)
{
    if (lost || b.ref.generation != current.ref.generation ||
        b.secure_epoch != current.secure_epoch ||
        b.local_session != current.local_session ||
        b.local_binding_epoch != current.local_binding_epoch ||
        b.installation_lifetime != current.installation_lifetime)
        return BLE_WIFI_OWNER_LOST;
    if (unavailable) return BLE_WIFI_OWNER_UNAVAILABLE;
    if (transition && !transition(b, context)) return BLE_WIFI_OWNER_REJECTED;
    if (transition && lose_after_transition) {
        lose_after_transition = false;
        lost = true;
    }
    return BLE_WIFI_OWNER_CURRENT;
}

static wifi_io_result_t rd(void *v,unsigned i,uint8_t *p,size_t cap,size_t *n)
{
    disk_t *d = v;
    assert(i < 2); ++d->reads; *n = 0;
    if (!d->lengths[i]) return WIFI_IO_MISSING;
    if (d->lengths[i] > cap) return WIFI_IO_INVALID;
    *n = d->lengths[i]; memcpy(p,d->slots[i],*n); return WIFI_IO_OK;
}
static bool wr(void *v,unsigned i,const uint8_t *p,size_t n)
{
    disk_t *d = v;
    assert(i < 2 && n <= WIFI_STORE_RECORD_MAX);
    memcpy(d->slots[i],p,n); d->lengths[i] = n; ++d->writes; return true;
}
static bool ok(void *v) { (void)v; return true; }
static uint64_t clock_ms(void *v) { return ((disk_t *)v)->time; }

static void init_with_wpa3(fixture_t *f,bool wpa3_supported)
{
    memset(f,0,sizeof(*f));
    current = (ble_carrier_lifetime_t){
        .ref = {.slot = 1u, .generation = 1u}, .secure_epoch = 1u,
        .local_session = 0x101u, .local_binding_epoch = 1u,
        .installation_lifetime = 1u, .local_created_ms = 0u,
        .local_deadline_ms = 300000u,
    };
    grant = lost = unavailable = lose_after_transition = false;
    consumed = 0; close_after_publication = NULL;
    wifi_store_io_t io = {&f->disk,rd,wr,ok,ok};
    wifi_recovery_hooks_t hooks = {&f->disk,clock_ms,NULL};
    assert(wifi_storage_init(&f->storage,io));
    assert(wifi_recovery_init(&f->recovery,&f->storage,1,
                              (wifi_recovery_policy_t){3,10000},hooks));
    assert(wifi_tx_init_with_wpa3_support(&f->tx,wifi_recovery_interface(&f->recovery),wpa3_supported));
    assert(wifi_owner_handoff_init(&f->owner,&f->tx,&f->recovery));
}
static void init(fixture_t *f) { init_with_wpa3(f,true); }
static bool apply_mode(fixture_t *f,uint8_t id,uint8_t mode,operation_context_t *op)
{
    uint8_t p[36] = {1,3,0,0};
    p[4] = id; p[20] = mode; p[21] = 4; p[22] = 8;
    memcpy(p+24,"TESTsynthetic",12);
    control_frame_parsed_t frame = {
        .version = CONTROL_FRAME_VERSION, .flags = CONTROL_FLAG_ACK_REQUIRED,
        .origin = 7u, .target = node_identity_get(), .command = CMD_GATEWAY_WIFI,
        .request_id = id, .payload = p, .payload_len = sizeof(p),
    };
    command_auth_carrier_t carrier = {0};
    bool queued = wifi_owner_submit_apply(&f->owner,&frame,&carrier,op);
    wifi_zero(p,sizeof(p));
    return queued;
}
static bool apply(fixture_t *f,uint8_t id,operation_context_t *op)
{ return apply_mode(f,id,1u,op); }
static void check_wiped(fixture_t *f)
{
    const uint8_t *p = (const uint8_t *)&f->owner.pending;
    for (size_t i = 0; i < sizeof(f->owner.pending); ++i) assert(!p[i]);
}
static wifi_owner_token_t start(fixture_t *f,uint8_t id)
{
    operation_context_t op = {0};
    wifi_owner_apply_result_t result;
    grant = true;
    assert(apply(f,id,&op));
    assert(f->tx.state != WIFI_TX_CONNECTING);
    assert(wifi_owner_handoff_step(&f->owner,&result) == WIFI_OWNER_STEP_APPLY);
    assert(result.request_id == id && result.origin == 7u &&
           result.target == node_identity_get() && result.result == WIFI_START_ACCEPTED);
    check_wiped(f);
    wifi_owner_token_t token;
    assert(wifi_owner_active_token(&f->owner,&token));
    return token;
}
static void work(fixture_t *f);
static void event(fixture_t *f,wifi_owner_token_t token,wifi_event_t e)
{
    if (e==WIFI_EVENT_ROLLBACK_SUCCESS || e==WIFI_EVENT_ROLLBACK_FAILED) {
        assert(!wifi_tx_rollback_ready(&f->tx));
        work(f);
        assert(wifi_owner_handoff_step(&f->owner,NULL)==WIFI_OWNER_STEP_IDLE);
        assert(wifi_tx_rollback_ready(&f->tx));
    }
    assert(wifi_owner_post_event(&f->owner,&token,e));
    assert(wifi_owner_handoff_step(&f->owner,NULL) == WIFI_OWNER_STEP_EVENT);
}
static void validate(fixture_t *f,wifi_owner_token_t token)
{
    ++f->disk.time; event(f,token,WIFI_EVENT_ASSOCIATED);
    ++f->disk.time; event(f,token,WIFI_EVENT_IP_READY);
    f->disk.time += 5000; event(f,token,WIFI_EVENT_STABILITY_COMPLETE);
    assert(f->tx.state == WIFI_TX_VALIDATED);
}
static void work(fixture_t *f)
{
    wifi_storage_job_t job;
    assert(wifi_recovery_job(&f->recovery,&job));
    assert(wifi_recovery_worker_run(&f->recovery,&job));
}

static void test_saturated_loss(void)
{
    fixture_t f; init(&f);
    wifi_owner_token_t token = start(&f,1);
    operation_context_t op = {0};
    grant = true;
    assert(!apply(&f,2,&op) && !grant && consumed == 2);
    assert(op.admission == OPERATION_ADMISSION_STATUS_REJECTED_BUSY);
    assert(!apply(&f,2,&op) && consumed == 2);
    assert(wifi_owner_post_event(&f.owner,&token,WIFI_EVENT_ASSOCIATED));
    assert(!wifi_owner_post_event(&f.owner,&token,WIFI_EVENT_IP_READY));
    lost = true;
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_EVENT);
    assert(!wifi_owner_post_event(&f.owner,&token,WIFI_EVENT_IP_READY));
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_LOSS);
    assert(f.tx.state == WIFI_TX_ROLLBACK && f.tx.carrier_lost && !f.disk.writes);
    event(&f,token,WIFI_EVENT_ROLLBACK_SUCCESS);
    assert(f.tx.state == WIFI_TX_FAILED);
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_IDLE);
    lost = false; ++current.ref.generation; ++current.local_session;
    wifi_owner_token_t next = start(&f,3);
    assert(next.ticket != token.ticket);
    assert(!wifi_owner_post_event(&f.owner,&token,WIFI_EVENT_ASSOCIATED));
    event(&f,next,WIFI_EVENT_ASSOCIATED);
}

static void test_ordering(void)
{
    fixture_t f; init(&f);
    wifi_owner_token_t token = start(&f,1); validate(&f,token);
    assert(!wifi_owner_post_cancel(&f.owner,current.ref,current.local_session+1u,token.id));
    assert(wifi_owner_post_cancel(&f.owner,current.ref,current.local_session,token.id));
    lost = true;
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_EVENT);
    assert(f.tx.state == WIFI_TX_ROLLBACK && f.tx.reason == 4u);
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_LOSS);
    event(&f,token,WIFI_EVENT_ROLLBACK_SUCCESS);
    assert(f.tx.state == WIFI_TX_CANCELLED && !f.disk.writes);

    init(&f); token = start(&f,1); validate(&f,token);
    unavailable = true;
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_BLOCKED);
    assert(f.tx.state == WIFI_TX_VALIDATED && !f.disk.writes);
    unavailable = false;
    lose_after_transition = true;
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_PROMOTION);
    assert(f.tx.state == WIFI_TX_COMMITTING);
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_LOSS);
    work(&f);
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_RECOVERY);
    assert(f.tx.state == WIFI_TX_COMMITTED && f.tx.generation == 1u &&
           f.tx.carrier_lost && f.disk.writes);
    wifi_response_t response;
    assert(!wifi_tx_project(&f.tx,4,&response));
}

/* Even continuous successful reservation attempts cannot consume every
 * gap before the owner attempts the gated promotion or recovery poll. */
static void test_owner_turn_radio(void)
{
    fixture_t f; init(&f);
    wifi_owner_token_t token = start(&f,1); validate(&f,token);
    assert(wifi_owner_post_event(&f.owner,&token,WIFI_EVENT_ASSOCIATED));
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_EVENT);
    assert(f.tx.state == WIFI_TX_VALIDATED);
    for (unsigned i=0;i<100u;++i) {
        assert(!wifi_owner_post_event(&f.owner,&token,WIFI_EVENT_ASSOCIATED));
        assert(!wifi_owner_post_cancel(&f.owner,current.ref,current.local_session,token.id));
    }
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_PROMOTION);
    assert(f.tx.state == WIFI_TX_COMMITTING);
    work(&f);
    assert(wifi_owner_post_event(&f.owner,&token,WIFI_EVENT_ASSOCIATED));
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_EVENT);
    for (unsigned i=0;i<100u;++i)
        assert(!wifi_owner_post_event(&f.owner,&token,WIFI_EVENT_ASSOCIATED));
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_RECOVERY);
    assert(f.tx.state == WIFI_TX_COMMITTED && f.disk.writes == 1u);
}
static void test_owner_turn_unavailable(void)
{
    fixture_t f; init(&f);
    wifi_owner_token_t token = start(&f,1); validate(&f,token);
    assert(wifi_owner_post_event(&f.owner,&token,WIFI_EVENT_ASSOCIATED));
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_EVENT);
    unavailable = true;
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_BLOCKED);
    assert(f.tx.state == WIFI_TX_VALIDATED && !f.disk.writes);
    unavailable = false;
    assert(wifi_owner_post_cancel(&f.owner,current.ref,current.local_session,token.id));
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_EVENT);
    assert(f.tx.state == WIFI_TX_ROLLBACK && f.tx.reason == 4u);
    /* Turn retired with rollback; the completion cannot be excluded. */
    event(&f,token,WIFI_EVENT_ROLLBACK_SUCCESS);
    assert(f.tx.state == WIFI_TX_CANCELLED && !f.disk.writes);
}
static void test_rollback_worker_progress(void)
{
    fixture_t f; init(&f); wifi_owner_token_t token=start(&f,1);
    unsigned reads=f.disk.reads;
    assert(wifi_owner_post_cancel(&f.owner,current.ref,current.local_session,token.id));
    assert(wifi_owner_handoff_step(&f.owner,NULL)==WIFI_OWNER_STEP_EVENT);
    assert(f.tx.state==WIFI_TX_ROLLBACK && !wifi_tx_rollback_ready(&f.tx));
    assert(f.disk.reads==reads);
    for(unsigned i=0;i<20;i++) {
        assert(wifi_owner_handoff_step(&f.owner,NULL)==WIFI_OWNER_STEP_IDLE);
        assert(wifi_owner_post_event(&f.owner,&token,WIFI_EVENT_ASSOCIATED));
        assert(wifi_owner_handoff_step(&f.owner,NULL)==WIFI_OWNER_STEP_EVENT);
        assert(!wifi_owner_post_event(&f.owner,&token,WIFI_EVENT_ASSOCIATED));
        assert(f.disk.reads==reads);
    }
    work(&f);
    assert(wifi_owner_handoff_step(&f.owner,NULL)==WIFI_OWNER_STEP_IDLE);
    assert(wifi_tx_rollback_ready(&f.tx) && f.disk.reads>reads);
    reads=f.disk.reads;
    assert(wifi_owner_post_event(&f.owner,&token,WIFI_EVENT_ROLLBACK_SUCCESS));
    assert(wifi_owner_handoff_step(&f.owner,NULL)==WIFI_OWNER_STEP_EVENT);
    assert(f.tx.state==WIFI_TX_CANCELLED && f.disk.reads==reads);
}

static void test_close(void)
{
    fixture_t f; init(&f);
    operation_context_t op = {0};
    wifi_owner_apply_result_t result;
    close_after_publication = &f.owner;
    grant = true;
    assert(apply(&f,1,&op));
    assert(wifi_owner_handoff_step(&f.owner,&result) == WIFI_OWNER_STEP_APPLY);
    assert(result.result == WIFI_START_UNAVAILABLE && f.tx.state == WIFI_TX_IDLE);
    check_wiped(&f);
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_BLOCKED);
    work(&f);
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_SHUTDOWN);
    grant = true; close_after_publication = NULL;
    assert(!apply(&f,2,&op) && !grant);
    assert(!f.disk.writes);
}

#ifdef UN_ADR091_COMMAND_QUALIFICATION
/* Gateway owner boundary evidence only; real ticket claim/ORE transfer is
 * separately exercised by the independent cross-repository fixture. */
bool ble_connection_context_wifi_response_clear(uint32_t ticket)
{
    (void)ticket;
    return true;
}
static bool local_submit(fixture_t *f,uint8_t operation,uint8_t id,
                         operation_context_t *op)
{
    uint8_t p[20] = {1,operation,0,0,id};
    control_frame_parsed_t frame = {
        .version = CONTROL_FRAME_VERSION, .flags = CONTROL_FLAG_ACK_REQUIRED,
        .origin = 7u, .target = node_identity_get(), .command = CMD_GATEWAY_WIFI,
        .request_id = 90u, .payload = p,
        .payload_len = operation <= 2u ? 4u : 20u,
    };
    return wifi_owner_submit_local(&f->owner,&frame,op,current,123u);
}
static wifi_owner_local_reply_t local_step(fixture_t *f)
{
    wifi_owner_local_reply_t reply;
    assert(wifi_owner_handoff_step_with_local(&f->owner,NULL,&reply) == WIFI_OWNER_STEP_LOCAL);
    assert(reply.ticket == 123u && reply.origin == node_identity_get() &&
           reply.target == 7u && reply.request_id == 90u);
    return reply;
}
static wifi_owner_local_reply_t local_call(fixture_t *f,uint8_t op,uint8_t id)
{
    operation_context_t admission = {0};
    assert(local_submit(f,op,id,&admission));
    assert(admission.admission == OPERATION_ADMISSION_STATUS_ACCEPTED);
    return local_step(f);
}
static void expect_success(const wifi_owner_local_reply_t *r,uint8_t operation,
                           uint16_t length,uint8_t phase)
{
    assert(r->result.result_class == OPERATION_RESULT_CLASS_TERMINAL_SUCCESS &&
           r->result.domain == OPERATION_RESULT_DOMAIN_SERVICE &&
           r->body_length == length && r->body[0] == 1u &&
           r->body[1] == operation && r->body[2] == phase);
}
static void expect_failure(const wifi_owner_local_reply_t *r,uint8_t domain,uint8_t code)
{
    assert(r->result.result_class == OPERATION_RESULT_CLASS_TERMINAL_FAILURE &&
           r->result.domain == domain && r->result.code == code && !r->body_length);
}
static void test_repeat_after_failed_apply_and_scan(void)
{
    fixture_t f; init(&f);
    wifi_owner_token_t first = start(&f,1);
    ++f.disk.time; event(&f,first,WIFI_EVENT_LINK_LOST);
    assert(f.tx.state == WIFI_TX_ROLLBACK);
    ++f.disk.time; event(&f,first,WIFI_EVENT_ROLLBACK_SUCCESS);
    assert(f.tx.state == WIFI_TX_FAILED);
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_IDLE);
    wifi_owner_local_reply_t scan = local_call(&f,2,0);
    expect_success(&scan,2,8,1);
    wifi_owner_scan_token_t job;
    assert(wifi_owner_scan_job(&f.owner,&job));
    assert(wifi_owner_scan_complete(&f.owner,job,true,NULL,0,false));
    wifi_owner_token_t second = start(&f,2);
    assert(second.ticket != first.ticket && f.tx.state == WIFI_TX_CONNECTING);
    assert(consumed == 2u && !f.disk.writes);
}
static void test_local_scan(void)
{
    fixture_t f; init(&f);
    wifi_owner_local_reply_t r = local_call(&f,1,0);
    expect_success(&r,1,12,0);
    assert(!r.body[8] && !r.body[10] && !r.body[11]);
    r = local_call(&f,2,0); expect_success(&r,2,8,1);
    wifi_owner_scan_token_t job;
    assert(wifi_owner_scan_job(&f.owner,&job));
    assert(!wifi_owner_scan_job(&f.owner,&job));
    grant = true;
    operation_context_t op = {0};
    assert(apply(&f,1,&op) && !grant && consumed == 1u);
    wifi_owner_apply_result_t a;
    assert(wifi_owner_handoff_step(&f.owner,&a) == WIFI_OWNER_STEP_APPLY);
    assert(a.result == WIFI_START_BUSY && f.tx.state == WIFI_TX_IDLE && !f.disk.writes);
    check_wiped(&f);
    wifi_scan_entry_t entries[8] = {0};
    for (unsigned i=0;i<8u;++i) {
        entries[i].ssid_len = 32u; entries[i].security = 1u;
        entries[i].rssi = -40; entries[i].channel = 6u;
        memset(entries[i].ssid,(int)('A'+i),32u);
    }
    f.disk.time = 9999u;
    assert(wifi_owner_scan_complete(&f.owner,job,true,entries,8u,true));
    assert(!wifi_owner_scan_complete(&f.owner,job,true,entries,8u,true));
    r = local_call(&f,2,0); expect_success(&r,2,296,0);
    assert(r.body[4] == 8u && r.body[5] == 1u);
    f.disk.time += 29999u;
    r = local_call(&f,2,0); expect_success(&r,2,296,0);
    ++f.disk.time;
    r = local_call(&f,2,0); expect_success(&r,2,8,1);
    wifi_owner_scan_token_t next;
    assert(wifi_owner_scan_job(&f.owner,&next));
    assert(next.serial != job.serial);
    assert(!wifi_owner_scan_complete(&f.owner,job,true,NULL,0,false));
    f.disk.time += 10000u;
    assert(wifi_owner_scan_abort_requested(&f.owner,next));
    r = local_call(&f,2,0); expect_failure(&r,OPERATION_RESULT_DOMAIN_ADMISSION,5u);
    grant = true; assert(apply(&f,2,&op) && consumed == 2u);
    assert(wifi_owner_handoff_step(&f.owner,&a) == WIFI_OWNER_STEP_APPLY);
    assert(a.result == WIFI_START_BUSY && !f.disk.writes);
    assert(wifi_owner_scan_complete(&f.owner,next,true,NULL,0,false));
    r = local_call(&f,2,0); expect_failure(&r,OPERATION_RESULT_DOMAIN_SERVICE,7u);
    r = local_call(&f,2,0); expect_success(&r,2,8,1);
    assert(wifi_owner_scan_job(&f.owner,&next));
    assert(wifi_owner_scan_complete(&f.owner,next,true,NULL,0,false));
    r = local_call(&f,2,0); expect_success(&r,2,8,2);
    ++current.local_session; ++current.local_binding_epoch;
    r = local_call(&f,2,0); expect_success(&r,2,8,1);
    assert(wifi_owner_scan_job(&f.owner,&next));
    wifi_owner_handoff_close(&f.owner);
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_BLOCKED);
    assert(wifi_owner_scan_abort_requested(&f.owner,next));
    assert(wifi_owner_scan_complete(&f.owner,next,false,NULL,0,false));
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_BLOCKED);
    work(&f);
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_SHUTDOWN);
}
static void test_owner_turn_local(void)
{
    fixture_t f; init(&f);
    wifi_owner_token_t token = start(&f,1); validate(&f,token);
    operation_context_t op = {0};
    wifi_owner_local_reply_t r = local_call(&f,1,0);
    expect_success(&r,1,12,0);
    for (unsigned i=0;i<100u;++i) {
        assert(!local_submit(&f,1,0,&op));
        assert(op.admission == OPERATION_ADMISSION_STATUS_REJECTED_BUSY);
        assert(!local_submit(&f,5,1,&op));
        assert(op.admission == OPERATION_ADMISSION_STATUS_REJECTED_BUSY);
    }
    /* A wrong ID cannot bypass the turn either. ID-specific rejection is
     * tested separately after admission is available. */
    assert(!local_submit(&f,5,2,&op));
    assert(op.admission == OPERATION_ADMISSION_STATUS_REJECTED_BUSY);
    assert(f.tx.state == WIFI_TX_VALIDATED && !f.disk.writes);
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_PROMOTION);
    work(&f);
    r = local_call(&f,4,1); expect_success(&r,4,28,1);
    for (unsigned i=0;i<100u;++i) assert(!local_submit(&f,4,1,&op));
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_RECOVERY);
    assert(f.tx.state == WIFI_TX_COMMITTED && f.disk.writes == 1u);
    r = local_call(&f,4,1); expect_success(&r,4,28,0);
    assert(!local_submit(&f,1,0,&op));
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_IDLE);
    r = local_call(&f,1,0); expect_success(&r,1,16,0);
    assert(f.disk.writes == 1u);
}
static void test_local_cancel(void)
{
    fixture_t f; init(&f);
    wifi_owner_token_t token = start(&f,1);
    /* Exercise the wrong-ID rejection while admission is open. Once the
     * transaction is VALIDATED, the first admitted event may reserve the
     * next owner turn; do not assume another Local request can overtake it. */
    wifi_owner_local_reply_t r = local_call(&f,4,1);
    expect_success(&r,4,28,1);
    assert(r.body[20] == 1u); /* CONNECTING */
    r = local_call(&f,5,2); expect_failure(&r,OPERATION_RESULT_DOMAIN_SERVICE,4u);
    assert(f.tx.state == WIFI_TX_CONNECTING && !f.disk.writes);
    validate(&f,token);
    /* Reserve the correct cancellation before the next owner turn so this
     * case still proves cancel-first ordering in VALIDATED. */
    operation_context_t op = {0};
    assert(local_submit(&f,5,1,&op));
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_BLOCKED);
    lost = true;
    r = local_step(&f); expect_success(&r,5,28,1);
    assert(f.tx.state == WIFI_TX_ROLLBACK && f.tx.reason == 4u);
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_LOSS);
    event(&f,token,WIFI_EVENT_ROLLBACK_SUCCESS);
    assert(f.tx.state == WIFI_TX_CANCELLED && !f.disk.writes);

    init(&f); token = start(&f,1); validate(&f,token);
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_PROMOTION);
    r = local_call(&f,5,1); expect_success(&r,5,28,1);
    assert(f.tx.state == WIFI_TX_COMMITTING && f.tx.deferred_reason == 4u);
    work(&f);
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_RECOVERY);
    assert(f.tx.state == WIFI_TX_COMMITTED && f.disk.writes == 1u);
    assert(wifi_owner_handoff_step(&f.owner,NULL) == WIFI_OWNER_STEP_IDLE);
    r = local_call(&f,5,1); expect_success(&r,5,28,0);
    assert(r.body[20] == 4u && f.disk.writes == 1u);
    r = local_call(&f,1,0); expect_success(&r,1,16,0);
    assert(r.body[7] == 1u && r.body[8] == 1u && r.body[9] == 1u);
    f.owner.committed_radio_state=2u;
    r = local_call(&f,1,0); assert(r.body[8] == 1u && r.body[9] == 2u);
    f.owner.committed_radio_state=3u;
    r = local_call(&f,1,0); assert(r.body[8] == 3u && r.body[9] == 3u);
    f.owner.committed_radio_state=4u;
    r = local_call(&f,1,0); assert(r.body[8] == 7u && r.body[9] == 4u);
    ++current.local_session; ++current.local_binding_epoch;
    r = local_call(&f,4,1); expect_failure(&r,OPERATION_RESULT_DOMAIN_SERVICE,4u);
    r = local_call(&f,5,1); expect_failure(&r,OPERATION_RESULT_DOMAIN_SERVICE,4u);
    r = local_call(&f,1,0); expect_success(&r,1,16,0);
    assert(f.disk.writes == 1u && consumed == 1u);
}
#endif

static wifi_promotion_result_t test_guard_result;
static wifi_promotion_result_t test_promotion_guard(const wifi_owner_token_t *token,
    bool (*admit)(void *), void *arg)
{
    assert(token->ticket && token->epoch);
    if(test_guard_result!=WIFI_PROMOTION_ADMITTED) return test_guard_result;
    return admit(arg) ? WIFI_PROMOTION_ADMITTED : WIFI_PROMOTION_CONTENDED;
}
static void test_guarded_promotion(void)
{
    fixture_t f; init(&f);
    wifi_owner_set_promotion_guard(&f.owner,test_promotion_guard);
    wifi_owner_token_t token=start(&f,1); validate(&f,token);
    test_guard_result=WIFI_PROMOTION_INVALID;
    assert(wifi_owner_handoff_step(&f.owner,NULL)==WIFI_OWNER_STEP_EVENT);
    assert(f.tx.state==WIFI_TX_ROLLBACK && !f.disk.writes);
    init(&f); wifi_owner_set_promotion_guard(&f.owner,test_promotion_guard);
    token=start(&f,1); validate(&f,token); test_guard_result=WIFI_PROMOTION_WAIT;
    assert(wifi_owner_handoff_step(&f.owner,NULL)==WIFI_OWNER_STEP_BLOCKED);
    assert(f.tx.state==WIFI_TX_VALIDATED && !f.disk.writes);
    f.disk.time+=2000u;
    assert(wifi_owner_handoff_step(&f.owner,NULL)==WIFI_OWNER_STEP_EVENT);
    assert(f.tx.state==WIFI_TX_ROLLBACK && !f.disk.writes);
    init(&f); wifi_owner_set_promotion_guard(&f.owner,test_promotion_guard);
    current.local_lifetime = LOCAL_SESSION_CONNECTION_BOUND;
    current.local_deadline_ms = 0u;
    f.disk.time = 900000u;
    token=start(&f,1); validate(&f,token); test_guard_result=WIFI_PROMOTION_ADMITTED;
    assert(wifi_owner_handoff_step(&f.owner,NULL)==WIFI_OWNER_STEP_PROMOTION);
    test_guard_result=WIFI_PROMOTION_INVALID;
    work(&f);
    assert(wifi_owner_handoff_step(&f.owner,NULL)==WIFI_OWNER_STEP_RECOVERY);
    assert(f.tx.state==WIFI_TX_COMMITTED && f.disk.writes==1u);
}
static void test_unsupported_capability(void)
{
    fixture_t f; init_with_wpa3(&f,false);
    operation_context_t op={0};
    wifi_owner_apply_result_t out;
    assert(!apply_mode(&f,1,2,&op) && consumed==0);
    grant=true;
    assert(apply_mode(&f,1,2,&op) && !grant && consumed==1);
    unsigned reads=f.disk.reads;
    assert(wifi_owner_handoff_step(&f.owner,&out)==WIFI_OWNER_STEP_APPLY);
    assert(out.result==WIFI_START_UNSUPPORTED && out.request_id==1);
    assert(f.tx.state==WIFI_TX_IDLE && !f.tx.ticket && !f.tx.recent_count);
    assert(!f.tx.generation && !f.disk.writes && f.disk.reads==reads);
    wifi_owner_token_t token;
    wifi_storage_job_t job;
    assert(!wifi_owner_active_token(&f.owner,&token));
    assert(!wifi_recovery_job(&f.recovery,&job));
    check_wiped(&f);
    assert(!apply_mode(&f,1,2,&op) && consumed==1);
    /* A new authorized request can use the rejected ID; no phantom candidate. */
    token=start(&f,1);
    assert(f.tx.state==WIFI_TX_CONNECTING && f.tx.ticket==1 && consumed==2);
    grant=true;
    assert(!apply_mode(&f,2,2,&op) && !grant && consumed==3);
    assert(op.admission==OPERATION_ADMISSION_STATUS_REJECTED_BUSY);
    init_with_wpa3(&f,false);
    grant=true; assert(apply_mode(&f,2,2,&op)); lost=true;
    assert(wifi_owner_handoff_step(&f.owner,&out)==WIFI_OWNER_STEP_APPLY);
    assert(out.result==WIFI_START_UNAVAILABLE && !f.tx.ticket);
    check_wiped(&f);
    init(&f);
    grant=true; assert(apply_mode(&f,3,2,&op));
    assert(wifi_owner_handoff_step(&f.owner,&out)==WIFI_OWNER_STEP_APPLY);
    assert(out.result==WIFI_START_ACCEPTED && f.tx.candidate.mode==2);
    check_wiped(&f);
}

static void test_factory_reset_retirement(void)
{
    fixture_t f; init(&f);
    operation_context_t op={0};
    grant=true;
    assert(apply(&f,1,&op));
    assert(!wifi_owner_handoff_fence_for_reset(&f.owner));
    wifi_owner_handoff_close(&f.owner);
    assert(wifi_owner_handoff_fence_for_reset(&f.owner));
    assert(f.owner.shutdown_complete);
    check_wiped(&f);
    assert(!f.tx.previous_loaded);
    assert(f.recovery.restart_required);
    grant=true;
    assert(!apply(&f,2,&op));
    assert(wifi_owner_handoff_fence_for_reset(&f.owner));
}

int main(void)
{
    test_factory_reset_retirement();
    test_unsupported_capability();
    test_guarded_promotion();
#ifdef UN_ADR091_COMMAND_QUALIFICATION
    test_local_scan();
    test_repeat_after_failed_apply_and_scan();
    test_local_cancel();
    test_owner_turn_local();
#endif
    test_saturated_loss();
    test_ordering();
    test_owner_turn_radio();
    test_owner_turn_unavailable();
    test_rollback_worker_progress();
    test_close();
    puts("Gateway owner handoff boundary tests passed (firmware APIs stubbed)");
    return 0;
}
