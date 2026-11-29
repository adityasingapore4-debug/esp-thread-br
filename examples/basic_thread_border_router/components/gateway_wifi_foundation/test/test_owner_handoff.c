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
    unsigned writes;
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
    assert(i < 2); *n = 0;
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

static void init(fixture_t *f)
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
    assert(wifi_tx_init(&f->tx,wifi_recovery_interface(&f->recovery)));
    assert(wifi_owner_handoff_init(&f->owner,&f->tx,&f->recovery));
}
static bool apply(fixture_t *f,uint8_t id,operation_context_t *op)
{
    uint8_t p[36] = {1,3,0,0};
    p[4] = id; p[20] = 1; p[21] = 4; p[22] = 8;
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
static void event(fixture_t *f,wifi_owner_token_t token,wifi_event_t e)
{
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

int main(void)
{
    test_saturated_loss();
    test_ordering();
    test_close();
    puts("Gateway owner handoff boundary tests passed (firmware APIs stubbed)");
    return 0;
}
