#include "ble_stack_diagnostics.h"
#include "wifi_ble_runtime.h"
#include "wifi_command_qualification.h"
#include "ble_wifi_qualification.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "sdkconfig.h"
#if CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN
#include "freertos/semphr.h"
#endif
#if CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN
#include "wifi_real_scan.h"
#include "wifi_store_nvs.h"
#endif
#include <string.h>
#include <stdlib.h>

#if !CONFIG_UN_GATEWAY_DEV_WIFI_BLE_QUALIFICATION || CONFIG_UN_GATEWAY_G1A_ENABLE_PRODUCT_TRAFFIC || \
    CONFIG_UN_GATEWAY_DEV_WIFI_SYNTHETIC_SELFTEST || CONFIG_UN_GATEWAY_DEV_P4_TLS_SMOKE || \
    CONFIG_SECURE_BOOT || CONFIG_SECURE_FLASH_ENC_ENABLED
#error "Forbidden physical Wi-Fi qualification profile"
#endif

/* This is the accepted owner composition, not the isolated self-test FSM
 * driver. The real development profile uses existing radio and NVS workers.
 * One task owns tx/recovery/scan. The host submits guarded requests and
 * performs terminal delivery from copied, secret-free replies. */
#define OWNER_STACK_BYTES 6144u
#define REPLY_QUEUE_DEPTH 2u
#define STORAGE_WORKER_STACK_BYTES 4096u
static const char *TAG = "adr091_ble_dev";
typedef struct {
    uint8_t slot[2][WIFI_STORE_RECORD_MAX];
    size_t length[2];
} ram_disk_t;
typedef struct {
    ram_disk_t disk;
#if CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN
    wifi_nvs_adapter_t nvs;
    SemaphoreHandle_t host_ready;
    real_scan_result_t scan_result;
    wifi_scan_entry_t scan_entries[8];
#if CONFIG_UN_GATEWAY_DEV_WIFI_REAL_APPLY
    wifi_owner_token_t radio_token;
    bool radio_dispatched, radio_dispatch_failed, restoring;
    uint8_t reconnect_failures;
    uint64_t reconnect_at;
#endif
#endif
    wifi_storage_t storage;
    wifi_recovery_t recovery;
    wifi_tx_t tx;
    wifi_owner_handoff_t owner;
    QueueHandle_t replies, storage_jobs;
    uint64_t dispatched_epoch, dispatched_stamp;
    /* Host-only completion credits. A credit covers the entire ingress
     * call, an admitted request awaiting the owner, its queued completion,
     * and host terminal disposition. Never reset on GAP/host reset. */
    unsigned reply_credits_used;
} runtime_t;
static runtime_t s_runtime;
static bool s_started;
static bool s_start_attempted;
static uint64_t monotonic_ms(void *ctx);
#if CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN
static portMUX_TYPE s_reset_gate=portMUX_INITIALIZER_UNLOCKED;
static wifi_ble_reset_status_t s_reset_status=WIFI_BLE_RESET_IDLE;
static unsigned s_reset_stage;
static uint64_t s_reset_started_ms;
static bool s_reset_radio_active;
static void set_reset_status(wifi_ble_reset_status_t status)
{
    portENTER_CRITICAL(&s_reset_gate);
    s_reset_status=status;
    portEXIT_CRITICAL(&s_reset_gate);
}
wifi_ble_reset_status_t wifi_ble_factory_reset_status(void)
{
    portENTER_CRITICAL(&s_reset_gate);
    wifi_ble_reset_status_t status=s_reset_status;
    portEXIT_CRITICAL(&s_reset_gate);
    return status;
}
bool wifi_ble_factory_reset_begin(void)
{
    if (!s_started) return false;
    wifi_owner_handoff_close(&s_runtime.owner);
    portENTER_CRITICAL(&s_reset_gate);
    if (s_reset_status==WIFI_BLE_RESET_IDLE) {
        s_reset_status=WIFI_BLE_RESET_PENDING;
        s_reset_started_ms=monotonic_ms(NULL);
    }
    bool ok=s_reset_status!=WIFI_BLE_RESET_FAILED;
    portEXIT_CRITICAL(&s_reset_gate);
    return ok;
}
bool wifi_ble_factory_reset_early(void)
{
    if (s_start_attempted || s_started) return false;
    if (real_radio_reset_begin()!=REAL_RESET_ABSENT) return false;
    wifi_nvs_adapter_t nvs;
    (void)wifi_nvs_boundary(&nvs);
    if (!real_radio_reset_driver() || !wifi_nvs_reset_cleanup(&nvs) ||
        !wifi_nvs_reset_legacy_cli_cleanup(&nvs)) return false;
    return true;
}
#endif
static uint64_t monotonic_ms(void *ctx) { (void)ctx; return (uint64_t)esp_timer_get_time()/1000u; }
#if !CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN
static wifi_io_result_t read_slot(void *ctx,unsigned slot,uint8_t *p,size_t cap,size_t *n)
{
    ram_disk_t *d = ctx;
    if (!d || slot > 1u || !p || !n) return WIFI_IO_ERROR;
    *n = 0;
    if (!d->length[slot]) return WIFI_IO_MISSING;
    if (d->length[slot] > cap) return WIFI_IO_INVALID;
    *n = d->length[slot];
    memcpy(p,d->slot[slot],*n);
    return WIFI_IO_OK;
}
static bool write_slot(void *ctx,unsigned slot,const uint8_t *p,size_t n)
{
    ram_disk_t *d = ctx;
    if (!d || slot > 1u || !p || n > WIFI_STORE_RECORD_MAX) return false;
    memcpy(d->slot[slot],p,n);
    d->length[slot] = n;
    return true;
}
static bool ram_ok(void *ctx) { return ctx != NULL; }
#endif

/* A hard byte allowlist BEFORE canonical Apply ingress. Only the historical
 * synthetic TEST/syntheti fixture is accepted, with a caller-selected nonzero
 * transaction ID. Real Wi-Fi credentials must never be sent to this build.
 * The canonical codec and Admin descriptor still verify the exact payload. */
static bool fixture_payload(const control_frame_parsed_t *f)
{
    if (!f || f->command != CMD_GATEWAY_WIFI || !f->payload || f->payload_len < 4u)
        return false;
    const uint8_t *p = f->payload;
    if (p[1] != 3u) return f->payload_len <= 20u;
#if CONFIG_UN_GATEWAY_DEV_WIFI_REAL_APPLY
    return true; /* Canonical codec and Admin/Local binding validate Apply. */
#elif CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN
    return false;
#else
    return f->payload_len == 36u && p[0] == 1u && !p[2] && !p[3] &&
        p[20] == 1u && p[21] == 4u && p[22] == 8u && !p[23] &&
        memcmp(p+24,"TESTsyntheti",12u) == 0;
#endif
}
static bool ingress(uint16_t conn,uint8_t *frame,uint16_t len,void *arg)
{
    runtime_t *r = arg;
    BLE_STACK_DIAG("gateway_ingress", "nimble_host");
    control_frame_parsed_t parsed;
    if (!control_frame_parse(frame,len,&parsed) || !fixture_payload(&parsed)) return false;
    /* Transport admission, before any ticket capture or Admin consumption.
     * A full credit budget is an ATT-level rejection, not an authorized
     * business BUSY. Owner-level BUSY still consumes the valid Admin grant. */
    if (r->reply_credits_used >= REPLY_QUEUE_DEPTH) {
        if (parsed.payload_len >= 2u && parsed.payload[1] == 3u)
            ESP_LOGW(TAG,"apply ingress req=%u rejected=reply_credits credits=%u",
                     (unsigned)parsed.request_id,r->reply_credits_used);
        return false;
    }
    ++r->reply_credits_used;
    wifi_qualification_reply_t reply;
    wifi_qualification_submit_t result =
        wifi_qualification_apply(&r->owner,conn,frame,len,&reply);
    if (parsed.payload_len >= 2u && parsed.payload[1] == 3u) {
        unsigned owner_control=wifi_owner_control_snapshot(&r->owner);
        ESP_LOGI(TAG,"apply ingress req=%u outcome=%u control=%u ore_class=%u ore_domain=%u ore_code=%u credits=%u",
                 (unsigned)parsed.request_id,(unsigned)result,owner_control,
                 (unsigned)reply.result.result_class,(unsigned)reply.result.domain,
                 (unsigned)reply.result.code,r->reply_credits_used);
    }
    if (result == WIFI_QUALIFICATION_QUEUED) return true;
    bool sent = result == WIFI_QUALIFICATION_REPLY_READY &&
        wifi_qualification_reply_submit(&reply);
    --r->reply_credits_used;
    return sent;
}
static void poll_reply(void *arg)
{
    runtime_t *r = arg;
#if CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN
    /* First callback proves the NimBLE host has completed sync. Never wait or
     * initialize radio from the host; wake only the main startup task. */
    static bool signalled;
    if (!signalled) { (void)xSemaphoreGive(r->host_ready); signalled=true; }
#endif
    wifi_qualification_reply_t reply;
    if (xQueueReceive(r->replies,&reply,0u) != pdTRUE) return;
    BLE_STACK_DIAG("gateway_reply", "nimble_host");
    /* A zero ticket is a completion whose canonical construction already
     * retired its affinity. Even this disposition returns its credit.
     * All physical submit/discard work stays on the host. */
    if (reply.ticket) (void)wifi_qualification_reply_submit(&reply);
    if (!r->reply_credits_used) abort(); /* impossible credit underflow */
    --r->reply_credits_used;
}
static void publish_reply(runtime_t *r,wifi_owner_step_t step,
                          wifi_qualification_reply_t *reply)
{
    if (step != WIFI_OWNER_STEP_APPLY && step != WIFI_OWNER_STEP_LOCAL) return;
    /* Every admitted request reserved a credit BEFORE publication. Each
     * APPLY/LOCAL step retires exactly one request and produces exactly one
     * completion, even if the ticket is zero. Thus at most DEPTH-1 entries
     * can already be queued for this send. The host alone returns credits.
     * No BLE mutex, ticket clear, logging or blocking wait on this path.
     * Failure can only indicate broken internal ownership/accounting; fail
     * stop this DEV image rather than overwrite/drop a live completion. */
    if (xQueueSend(r->replies,reply,0u) != pdTRUE) abort();
    memset(reply,0,sizeof(*reply)); /* transferred by value */
}
#if !CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN
static void synthetic_radio(runtime_t *r)
{
    wifi_owner_token_t token;
    if (!wifi_owner_active_token(&r->owner,&token)) return;
    const uint64_t t = monotonic_ms(NULL);
    wifi_event_t event;
    switch (r->tx.state) {
    case WIFI_TX_CONNECTING: event = WIFI_EVENT_ASSOCIATED; break;
    case WIFI_TX_VALIDATING_IP: event = WIFI_EVENT_IP_READY; break;
    case WIFI_TX_STABILITY:
        if (t < r->tx.stable_ms || t-r->tx.stable_ms < 5000u) return;
        event = WIFI_EVENT_STABILITY_COMPLETE;
        break;
    case WIFI_TX_ROLLBACK:
        if (!wifi_tx_rollback_ready(&r->tx)) return;
        event = WIFI_EVENT_ROLLBACK_SUCCESS; break;
    default: return;
    }
    /* A rejected event is retried on the next scheduled step for the same
     * active identity/state; no late callback or inferred hardware success. */
    (void)wifi_owner_post_event(&r->owner,&token,event);
}
static void synthetic_scan(runtime_t *r)
{
    wifi_owner_scan_token_t token;
    if (!wifi_owner_scan_job(&r->owner,&token)) return;
    /* Fixed non-secret maximum-size snapshot for actual BLE fragmentation.
     * No external scan worker exists in this profile; immediately quiescent. */
    wifi_scan_entry_t entries[8] = {0};
    for (size_t i=0;i<8u;++i) {
        entries[i].ssid_len = 32u;
        entries[i].security = 1u;
        entries[i].rssi = -45;
        entries[i].channel = 6u;
        memset(entries[i].ssid,(int)('A'+i),32u);
    }
    (void)wifi_owner_scan_complete(&r->owner,token,true,entries,8u,true);
}
#else
#if CONFIG_UN_GATEWAY_DEV_WIFI_REAL_APPLY
static real_station_token_t station_token(wifi_owner_token_t t)
{
    real_station_token_t x={.epoch=t.epoch,.ticket=t.ticket,.prior_generation=t.prior_generation};
    memcpy(x.id,t.id,sizeof(x.id)); return x;
}
#if CONFIG_UN_GATEWAY_DEV_WIFI_PERSISTENCE
static wifi_promotion_result_t radio_promotion_guard(const wifi_owner_token_t *token,
    bool (*admit)(void *), void *arg)
{
    switch(real_station_guard_promotion(station_token(*token),admit,arg)) {
    case REAL_PROMOTION_ADMITTED: return WIFI_PROMOTION_ADMITTED;
    case REAL_PROMOTION_CONTENDED: return WIFI_PROMOTION_CONTENDED;
    case REAL_PROMOTION_WAIT: return WIFI_PROMOTION_WAIT;
    default: return WIFI_PROMOTION_INVALID;
    }
}
typedef struct { runtime_t *runtime; wifi_owner_token_t token; } validation_publication_t;
static bool publish_validation(void *arg)
{
    validation_publication_t *p=arg;
    return wifi_owner_post_event(&p->runtime->owner,&p->token,WIFI_EVENT_STABILITY_COMPLETE);
}
#endif
static bool matching_token(wifi_owner_token_t a, wifi_owner_token_t b)
{ return a.epoch==b.epoch && a.ticket==b.ticket && a.prior_generation==b.prior_generation && !memcmp(a.id,b.id,16); }
static bool submit_committed(runtime_t *r)
{
    if (!r->tx.previous_loaded || !r->tx.generation || r->tx.boundary_unresolved ||
        r->recovery.restarting || r->recovery.restart_required ||
        r->recovery.state==WIFI_REC_OUTCOME_UNKNOWN ||
        r->recovery.state==WIFI_REC_RECOVERY_REQUIRED ||
        r->recovery.state==WIFI_REC_RESTART_REQUIRED) return false;
    real_station_config_t config={.mode=r->tx.previous.mode,.ssid_len=r->tx.previous.ssid_len,.secret_len=r->tx.previous.secret_len};
    memcpy(config.ssid,r->tx.previous.ssid,sizeof(config.ssid));
    memcpy(config.secret,r->tx.previous.secret,sizeof(config.secret));
    bool submitted=real_station_submit_committed(&config);
    wifi_zero(&config,sizeof(config));
    return submitted;
}
static void maintenance_poll(runtime_t *r)
{
    real_station_status_t st={0};
    if(real_station_status(&st)) {
        if(!st.maintenance) {
            if(!st.finished) real_station_stop(st.token);
            else if(st.cleanup_ok) (void)real_station_release(st.token);
            return;
        }
        if(st.finished) {
            if(!st.cleanup_ok || !real_station_release_committed()) return;
            if(r->reconnect_failures<5u) ++r->reconnect_failures;
            r->reconnect_at=monotonic_ms(NULL)+(1000u << r->reconnect_failures);
        } else if(st.ip_ready && !st.failed) {
            r->reconnect_failures=0;
        }
        return;
    }
    if(monotonic_ms(NULL)>=r->reconnect_at) (void)submit_committed(r);
}
static void real_station_poll(runtime_t *r)
{
    wifi_owner_token_t token;
    if(!wifi_owner_active_token(&r->owner,&token)) { r->restoring=false; maintenance_poll(r); return; }
    /* The owner can retain the transaction slot briefly after publishing its
     * terminal result. A restored committed connection must not be stopped in
     * that interval as if it were still yielding to a candidate. */
    if(r->tx.state==WIFI_TX_COMMITTED) {
        real_station_token_t promoted=station_token(token);
        if(!real_station_promote(promoted)) {
            real_station_status_t completed={0};
            if(real_station_status(&completed) && !completed.maintenance) {
                if(!completed.finished) real_station_stop(promoted);
                else if(completed.cleanup_ok) (void)real_station_release(promoted);
            }
        }
        return;
    }
    if(r->tx.state==WIFI_TX_IDLE ||
       r->tx.state==WIFI_TX_FAILED || r->tx.state==WIFI_TX_CANCELLED) return;
    /* Post-gate radio loss cannot revoke storage. Worker cleanup and the
     * committed handoff/rejoin handle it after the durable disposition. */
    if(r->tx.state==WIFI_TX_COMMITTING) return;
    real_station_token_t expected=station_token(token);
    real_station_status_t st={0};
    bool have=real_station_status(&st);
    if(!r->radio_dispatched || !matching_token(token,r->radio_token)) {
        r->radio_token=token; r->radio_dispatched=true; r->radio_dispatch_failed=false; r->restoring=false;
    }
    if(r->tx.state==WIFI_TX_ROLLBACK) {
        if(have && !st.maintenance) {
            bool match=st.token.epoch==expected.epoch && st.token.ticket==expected.ticket &&
                st.token.prior_generation==expected.prior_generation && !memcmp(st.token.id,expected.id,16);
            if(!match) return;
            if(!st.finished) { real_station_stop(expected); return; }
            if(!st.cleanup_ok) {
                if(wifi_tx_rollback_ready(&r->tx)) (void)wifi_owner_post_event(&r->owner,&token,WIFI_EVENT_ROLLBACK_FAILED);
                return;
            }
            if(!real_station_release(expected)) return;
            have=false;
        }
        if(!wifi_tx_rollback_ready(&r->tx)) return;
        if(!r->tx.generation) {
            if(have && st.maintenance) { real_station_stop_committed(); return; }
            (void)wifi_owner_post_event(&r->owner,&token,WIFI_EVENT_ROLLBACK_SUCCESS);
            return;
        }
        if(have && st.maintenance && !r->restoring) {
            if(!st.finished) { real_station_stop_committed(); return; }
            if(!st.cleanup_ok || !real_station_release_committed()) {
                (void)wifi_owner_post_event(&r->owner,&token,WIFI_EVENT_ROLLBACK_FAILED); return;
            }
            have=false;
        }
        if(!have) {
            if(!r->restoring) {
                if(submit_committed(r)) r->restoring=true;
                else (void)wifi_owner_post_event(&r->owner,&token,WIFI_EVENT_ROLLBACK_FAILED);
            }
            else (void)wifi_owner_post_event(&r->owner,&token,WIFI_EVENT_ROLLBACK_FAILED);
            return;
        }
        if(!st.maintenance) return;
        if(st.ip_ready && !st.failed && !st.finished) {
            (void)wifi_owner_post_event(&r->owner,&token,WIFI_EVENT_ROLLBACK_SUCCESS);
        } else if(st.finished || st.failed) {
            (void)wifi_owner_post_event(&r->owner,&token,WIFI_EVENT_ROLLBACK_FAILED);
        }
        return;
    }
    /* Committed maintenance yields before an admitted candidate may touch the
     * radio; cleanup failure retains exclusion rather than reusing the SDK. */
    if(have && st.maintenance) {
        if(!st.finished) real_station_stop_committed();
        else if(st.cleanup_ok) (void)real_station_release_committed();
        else r->radio_dispatch_failed=true;
        if(!r->radio_dispatch_failed && monotonic_ms(NULL)-r->tx.started_ms<45000u) return;
    }
    if(r->tx.state==WIFI_TX_CONNECTING && !have && !r->radio_dispatch_failed) {
        real_station_config_t config={.mode=r->tx.candidate.mode,.ssid_len=r->tx.candidate.ssid_len,.secret_len=r->tx.candidate.secret_len};
        memcpy(config.ssid,r->tx.candidate.ssid,sizeof(config.ssid));
        memcpy(config.secret,r->tx.candidate.secret,sizeof(config.secret));
        bool submitted=real_station_submit(expected,&config); wifi_zero(&config,sizeof(config));
        if(submitted) { have=real_station_status(&st); }
    }
    bool matching=have && !st.maintenance && st.token.epoch==expected.epoch && st.token.ticket==expected.ticket &&
        st.token.prior_generation==expected.prior_generation && !memcmp(st.token.id,expected.id,16);
    wifi_event_t event;
    if(r->radio_dispatch_failed || (matching && st.failed)) event=WIFI_EVENT_LINK_LOST;
    else if(monotonic_ms(NULL)-r->tx.started_ms>=45000u) event=WIFI_EVENT_TIMEOUT;
    else if(matching && st.associated && r->tx.state==WIFI_TX_CONNECTING) event=WIFI_EVENT_ASSOCIATED;
    else if(matching && st.ip_ready && r->tx.state==WIFI_TX_VALIDATING_IP) event=WIFI_EVENT_IP_READY;
#if CONFIG_UN_GATEWAY_DEV_WIFI_PERSISTENCE
    else if(matching && r->tx.state==WIFI_TX_STABILITY) {
        validation_publication_t p={.runtime=r,.token=token};
        if(real_station_publish_validation(expected,r->tx.stable_ms,r->tx.started_ms,publish_validation,&p))
            ESP_LOGI(TAG,"candidate observed stability admitted to owner");
        return;
    }
#endif
    else return;
    (void)wifi_owner_post_event(&r->owner,&token,event);
}
#endif
static void real_scan_poll(runtime_t *r)
{
    if (real_scan_receive(&r->scan_result)) {
        real_scan_result_t *result=&r->scan_result;
        for(unsigned i=0;i<result->count;i++) {
            r->scan_entries[i].ssid_len=result->entries[i].ssid_len;
            r->scan_entries[i].security=result->entries[i].security;
            r->scan_entries[i].rssi=result->entries[i].rssi;
            r->scan_entries[i].channel=result->entries[i].channel;
            memcpy(r->scan_entries[i].ssid,result->entries[i].ssid,32u);
        }
        wifi_owner_scan_token_t token={result->token.epoch,result->token.serial};
        (void)wifi_owner_scan_complete(&r->owner,token,true,r->scan_entries,
                                       result->count,result->truncated);
        memset(r->scan_entries,0,sizeof(r->scan_entries));
        memset(result,0,sizeof(*result));
    }
    wifi_owner_scan_token_t token;
    if(wifi_owner_scan_job(&r->owner,&token)) {
        real_scan_token_t job={token.epoch,token.serial};
        if(!real_scan_submit(job))
            (void)wifi_owner_scan_complete(&r->owner,token,false,NULL,0u,false);
    }
}
#endif
static void storage_worker(void *arg)
{
    runtime_t *r = arg;
    wifi_storage_job_t job;
    for (;;) {
        if (xQueueReceive(r->storage_jobs,&job,portMAX_DELAY)==pdTRUE)
            (void)wifi_recovery_worker_run(&r->recovery,&job);
    }
}
#if CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN
static void factory_reset_step(runtime_t *r)
{
    if (s_reset_stage<3u && monotonic_ms(NULL)-s_reset_started_ms>30000u) {
        set_reset_status(WIFI_BLE_RESET_FAILED);
        return;
    }
    if (s_reset_stage==0u) {
        real_reset_start_t start=real_radio_reset_begin();
        if (start==REAL_RESET_WAIT) return;
        if (start==REAL_RESET_FAILED) {
            set_reset_status(WIFI_BLE_RESET_FAILED);
            return;
        }
        s_reset_radio_active=start==REAL_RESET_ACTIVE;
        s_reset_stage=1u;
    }
    if (s_reset_stage==1u) {
        if (s_reset_radio_active && !real_radio_reset_quiescent()) return;
        if (s_reset_radio_active && real_radio_reset_failed()) {
            set_reset_status(WIFI_BLE_RESET_FAILED);
            return;
        }
        s_reset_stage=2u;
    }
    if (s_reset_stage==2u) {
        if (!wifi_owner_handoff_fence_for_reset(&r->owner)) return;
        s_reset_stage=3u;
    }
    if (s_reset_stage==3u) {
        if (!real_radio_reset_driver()) {
            set_reset_status(WIFI_BLE_RESET_FAILED);
            return;
        }
        s_reset_stage=4u;
    }
    if (s_reset_stage==4u) {
        if (!wifi_nvs_reset_cleanup(&r->nvs) ||
            !wifi_nvs_reset_legacy_cli_cleanup(&r->nvs)) {
            set_reset_status(WIFI_BLE_RESET_FAILED);
            return;
        }
        s_reset_stage=5u;
        set_reset_status(WIFI_BLE_RESET_COMPLETE);
    }
}
#endif
static void owner_task(void *arg)
{
    runtime_t *r = arg;
    TickType_t period = pdMS_TO_TICKS(10u);
    if (!period) period = 1u;
    BLE_STACK_DIAG("gateway_owner_start", "gateway_owner");
    for (;;) {
#if CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN
        wifi_ble_reset_status_t reset=wifi_ble_factory_reset_status();
        if (reset!=WIFI_BLE_RESET_IDLE) {
            if (reset==WIFI_BLE_RESET_PENDING) factory_reset_step(r);
            vTaskDelay(period);
            continue;
        }
#endif
#if CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN && CONFIG_UN_GATEWAY_DEV_WIFI_REAL_APPLY
        /* Only committed maintenance is allowed to supply status flags. */
        real_station_status_t committed_status={0};
        r->owner.committed_radio_state=0u;
        if (real_station_status(&committed_status) && committed_status.maintenance &&
            !committed_status.finished && !committed_status.failed) {
            r->owner.committed_radio_state=committed_status.ip_ready ? 4u :
                committed_status.associated ? 3u : 2u;
        }
#endif
#if !CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN
        synthetic_radio(r);
#endif
        wifi_qualification_reply_t reply;
        wifi_owner_step_t step = wifi_qualification_step(&r->owner,&reply);
        if (step == WIFI_OWNER_STEP_APPLY) {
            ESP_LOGI(TAG,"apply owner req=%u ore_class=%u ore_domain=%u ore_code=%u tx_state=%u scan_running=%u recovery=%u",
                     (unsigned)reply.request_id,(unsigned)reply.result.result_class,
                     (unsigned)reply.result.domain,(unsigned)reply.result.code,
                     (unsigned)r->tx.state,(unsigned)r->owner.scan.running,
                     (unsigned)r->recovery.state);
        }
        if (step != WIFI_OWNER_STEP_IDLE && step != WIFI_OWNER_STEP_BLOCKED)
            BLE_STACK_DIAG("gateway_owner_step", "gateway_owner");
        publish_reply(r,step,&reply);
#if CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN
#if CONFIG_UN_GATEWAY_DEV_WIFI_REAL_APPLY
        real_station_poll(r);
#endif
        real_scan_poll(r);
#else
        synthetic_scan(r);
#endif
        /* Jobs contain copied identity only. Send each dispatch stamp once;
         * delayed stale jobs remain harmless and cannot overwrite a new job. */
        wifi_storage_job_t job;
        if (wifi_recovery_job(&r->recovery,&job) &&
            (job.epoch!=r->dispatched_epoch || job.stamp!=r->dispatched_stamp) &&
            xQueueSend(r->storage_jobs,&job,0u)==pdTRUE) {
            r->dispatched_epoch=job.epoch; r->dispatched_stamp=job.stamp;
        }
        vTaskDelay(period);
    }
}
bool wifi_ble_runtime_start(void)
{
    if (s_started) return false;
    s_start_attempted = true;
    runtime_t *r = &s_runtime;
#if CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN
    wifi_store_io_t io = wifi_nvs_boundary(&r->nvs);
#else
    wifi_store_io_t io = {&r->disk,read_slot,write_slot,ram_ok,ram_ok};
#endif
    wifi_recovery_hooks_t hooks = {NULL,monotonic_ms,NULL};
    /* Only a deterministic build capability is admission authority. Scan
     * records are advisory and cannot establish the security of a future AP. */
#if CONFIG_UN_GATEWAY_DEV_WIFI_REAL_APPLY && !CONFIG_ESP_WIFI_ENABLE_WPA3_SAE
    const bool wpa3_supported=false;
#else
    const bool wpa3_supported=true;
#endif
    if (!wifi_storage_init(&r->storage,io) ||
        !wifi_recovery_init(&r->recovery,&r->storage,1u,
                            (wifi_recovery_policy_t){3u,10000u},hooks) ||
        !wifi_tx_init_with_wpa3_support(&r->tx,wifi_recovery_interface(&r->recovery),wpa3_supported) ||
        !wifi_recovery_seal_boot(&r->recovery) ||
        !wifi_owner_handoff_init(&r->owner,&r->tx,&r->recovery)) return false;
#if CONFIG_UN_GATEWAY_DEV_WIFI_PERSISTENCE
    wifi_owner_set_promotion_guard(&r->owner,radio_promotion_guard);
#endif
    r->replies = xQueueCreate(REPLY_QUEUE_DEPTH,sizeof(wifi_qualification_reply_t));
    r->storage_jobs = xQueueCreate(1u,sizeof(wifi_storage_job_t));
#if CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN
    r->host_ready=xSemaphoreCreateBinary();
    if (!r->host_ready) {
        if (r->replies) vQueueDelete(r->replies);
        if (r->storage_jobs) vQueueDelete(r->storage_jobs);
        return false;
    }
#endif
    if (!r->replies || !r->storage_jobs) {
        if (r->replies) vQueueDelete(r->replies);
        if (r->storage_jobs) vQueueDelete(r->storage_jobs);
#if CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN
        vSemaphoreDelete(r->host_ready);
#endif
        return false;
    }
    if (!ble_wifi_dev_register(ingress,poll_reply,r)) {
        vQueueDelete(r->replies);
        vQueueDelete(r->storage_jobs);
#if CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN
        vSemaphoreDelete(r->host_ready);
#endif
        return false;
    }
    /* Startup failure is fatal in app_main; no host is started in that case.
     * Boot-lifetime objects are not reinitialized, destroyed or rebound. */
    if (xTaskCreate(storage_worker,"adr091_store",STORAGE_WORKER_STACK_BYTES,r,4,NULL) != pdPASS)
        return false;
    if (xTaskCreate(owner_task,"adr091_ble_dev",OWNER_STACK_BYTES,r,5,NULL) != pdPASS)
        return false;
    s_started = true;
#if CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN
#if CONFIG_UN_GATEWAY_DEV_WIFI_REAL_APPLY
#if CONFIG_UN_GATEWAY_DEV_WIFI_PERSISTENCE
    ESP_LOGW(TAG,"DEV ONLY: authenticated real Apply; guarded persistent promotion enabled");
#else
    ESP_LOGW(TAG,"DEV ONLY: authenticated real Apply; promotion disabled");
#endif
#else
    ESP_LOGW(TAG,"DEV ONLY: real scan, no station connection or credential writes");
#endif
#else
    ESP_LOGW(TAG,"DEV ONLY: synthetic Wi-Fi BLE owner; no real credentials or radio");
#endif
    return true;
}

#if CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN
bool wifi_ble_start_real_scan(void)
{
    if (!s_started || xSemaphoreTake(s_runtime.host_ready,pdMS_TO_TICKS(5000u))!=pdTRUE)
        return false;
    return real_scan_start();
}
#endif
