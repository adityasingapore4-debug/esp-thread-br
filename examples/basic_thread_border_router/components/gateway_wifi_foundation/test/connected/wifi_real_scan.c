#include "wifi_real_scan.h"
#include "wifi_reset_driver.h"
#include "ble_stack_diagnostics.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_log.h"
#include "esp_netif_net_stack.h"
#include "lwip/netif.h"
#include "lwip/dhcp.h"
#include "lwip/ip4_addr.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include <string.h>

#if !CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN || CONFIG_UN_GATEWAY_DEV_P4_AUTH_PREPARE
#error "Real scan requires the development profile without P4 preparation"
#endif
#define REAL_SCAN_WORKER_STACK_BYTES 4096u
static const char *TAG="adr091_real_scan";
typedef struct { bool station; real_scan_token_t scan; } radio_job_t;
static QueueHandle_t s_jobs, s_results;
static portMUX_TYPE s_station_gate=portMUX_INITIALIZER_UNLOCKED;
static real_station_config_t s_station_config;
static real_station_status_t s_station_status;
static bool s_station_busy, s_station_stop, s_radio_fenced;
static bool s_reset_requested, s_reset_quiescent, s_reset_failed;
typedef enum { RADIO_NOT_STARTED, RADIO_STARTING, RADIO_ACTIVE, RADIO_FAILED } radio_life_t;
static radio_life_t s_radio_life;
static unsigned s_submit_inflight;
static uint32_t s_submit_serial;
static esp_netif_t *s_sta;
#if !LWIP_NETIF_EXT_STATUS_CALLBACK
#error "ADR-091 requires lwIP extended netif callbacks"
#endif
/* These objects live for the entire process. lwIP registration and removal
 * happen only on its TCP/IP thread; callbacks never retain an attempt pointer. */
static netif_ext_callback_t s_netif_observer;
static struct netif *s_observed_netif;
static bool s_observer_armed, s_observer_invalid;
static uint64_t s_disconnect_sequence;
#define OBSERVATION_MAX_GAP_US 750000u
#define OBSERVATION_WINDOW_US 5000000u
/* Exact-reservation evidence, accessed only under the station gate. */
static uint64_t s_observed_since_us, s_sample_start_us, s_sample_end_us;
static uint64_t s_final_request_us;
static bool s_validation_published;
#ifdef UN_ADR091_WIFI_TRANSITION_QUALIFY
#if !CONFIG_UN_GATEWAY_DEV_WIFI_PERSISTENCE || !defined(UN_ADR091_WIFI_SECURITY_DIAGNOSTICS)
#error "Transition evidence qualification requires persistent development diagnostics"
#endif
/* ADR-091 Addendum 02: observed security evidence, not an SDK event-drain
 * guarantee. All state accesses in the worker and callbacks are serialized
 * on s_station_gate. No callback pointer or password is retained. */
typedef struct {
    bool open, seen, invalid, required;
    uint8_t ssid[32], ssid_len, bssid[6];
    uint16_t live_aid; /* Bound by the first qualifying live sample, not by event->aid. */
    wifi_auth_mode_t authmode;
} station_security_evidence_t;
typedef enum {
    SECURITY_PENDING, SECURITY_MATCH, SECURITY_REJECT
} station_security_result_t;
static void security_evidence_begin(station_security_evidence_t *e)
{
    memset(e,0,sizeof(*e));
    e->open=true;
}
static void security_evidence_close(station_security_evidence_t *e)
{
    memset(e,0,sizeof(*e));
}
static void security_evidence_disconnect(station_security_evidence_t *e)
{
    if(e->open) e->invalid=true;
}
static void security_evidence_connected(station_security_evidence_t *e,
                                        const wifi_event_sta_connected_t *event)
{
    if(!e->open || e->invalid) return;
    if(e->seen || !event || !event->ssid_len ||
       event->ssid_len>sizeof(e->ssid)) {
        e->invalid=true;
        return;
    }
    e->seen=true;
    e->ssid_len=event->ssid_len;
    memcpy(e->ssid,event->ssid,event->ssid_len);
    memcpy(e->bssid,event->bssid,sizeof(e->bssid));
    /* FC61 / pinned IDF: event AID has been zero or different from the
     * live SDK AID despite valid association. It is not authority.
     * The live sample binds its own nonzero AID under the station gate. */
    e->authmode=event->authmode;
}
/* Only the WPA3 + transition case uses this evidence; never infer the
 * negotiated method from an advertised AP authmode. A sample cannot use
 * a connected event received after sampling began. */
static station_security_result_t security_evidence_sample(
    station_security_evidence_t *e, bool seen_before,
    bool matching_ap, const wifi_ap_record_t *ap, bool aid_ok, uint16_t aid,
    const uint8_t *ssid, uint8_t ssid_len, uint8_t mode)
{
    if(!e->open || e->invalid || !matching_ap || !ap ||
       mode!=2 || ap->authmode!=WIFI_AUTH_WPA2_WPA3_PSK)
        return SECURITY_REJECT;
    if(!seen_before || !e->seen) return SECURITY_PENDING;
    if(!aid_ok || !aid || (e->live_aid && aid!=e->live_aid) ||
       e->authmode!=WIFI_AUTH_WPA3_PSK ||
       e->ssid_len!=ssid_len || memcmp(e->ssid,ssid,ssid_len) ||
       memcmp(e->bssid,ap->bssid,sizeof(e->bssid)))
        return SECURITY_REJECT;
    /* AID is a continuity observation within this reservation, not a
     * globally unique attempt token. Event mode supplements the enforced
     * WPA3/SAE/PMF configuration; it cannot establish live association. */
    if(!e->live_aid) e->live_aid=aid;
    return SECURITY_MATCH;
}
static station_security_evidence_t s_security;
#endif
static void observation_netif_changed(struct netif *netif, netif_nsc_reason_t reason,
                                      const netif_ext_callback_args_t *args)
{
    (void)args;
    if (netif != s_observed_netif || !(reason & (LWIP_NSC_LINK_CHANGED |
        LWIP_NSC_STATUS_CHANGED | LWIP_NSC_IPV4_ADDRESS_CHANGED |
        LWIP_NSC_IPV4_NETMASK_CHANGED | LWIP_NSC_IPV4_GATEWAY_CHANGED |
        LWIP_NSC_NETIF_REMOVED))) return;
    portENTER_CRITICAL(&s_station_gate);
    if (s_observer_armed) s_observer_invalid=true;
    portEXIT_CRITICAL(&s_station_gate);
}
static void observation_disconnect(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)base; (void)id; (void)data;
    portENTER_CRITICAL(&s_station_gate);
    if (s_disconnect_sequence != UINT64_MAX) ++s_disconnect_sequence;
#ifdef UN_ADR091_WIFI_TRANSITION_QUALIFY
    security_evidence_disconnect(&s_security);
    if(s_security.required && s_security.invalid) s_observer_invalid=true;
#endif
    if (s_observer_armed) s_observer_invalid=true;
    portEXIT_CRITICAL(&s_station_gate);
}
#ifdef UN_ADR091_WIFI_SECURITY_DIAGNOSTICS
/* In diagnostic builds this logs mode only. In transition qualification
 * it also supplies supplemental security evidence; no event alone grants
 * attempt or persistence authority. No raw identifiers or secrets logged. */
static void security_diagnostic_connected(void *arg, esp_event_base_t base,
                                          int32_t id, void *data)
{
    (void)arg; (void)base; (void)id;
    const wifi_event_sta_connected_t *event=data;
#ifdef UN_ADR091_WIFI_TRANSITION_QUALIFY
    portENTER_CRITICAL(&s_station_gate);
    security_evidence_connected(&s_security,event);
    if(s_security.required && s_security.invalid) s_observer_invalid=true;
    portEXIT_CRITICAL(&s_station_gate);
#endif
    if(event) ESP_LOGI(TAG,"R5 connected sdk_authmode=%u",(unsigned)event->authmode);
}
#endif
static esp_err_t observation_register(void *unused)
{
    (void)unused;
    s_observed_netif=esp_netif_get_netif_impl(s_sta);
    if (!s_observed_netif) return ESP_FAIL;
    netif_add_ext_callback(&s_netif_observer,observation_netif_changed);
    return ESP_OK;
}
static esp_err_t observation_remove(void *unused)
{
    (void)unused;
    netif_remove_ext_callback(&s_netif_observer);
    s_observed_netif=NULL;
    return ESP_OK;
}
static bool same_station(real_station_token_t a, real_station_token_t b)
{ return a.epoch==b.epoch && a.ticket==b.ticket && a.prior_generation==b.prior_generation && !memcmp(a.id,b.id,16); }
static void wipe(void *ptr,size_t n) { volatile uint8_t *p=ptr; while(n--) *p++=0; }

static wifi_ap_record_t s_records[8];
static bool s_started;
static portMUX_TYPE s_ready_gate=portMUX_INITIALIZER_UNLOCKED;
static bool ready(void)
{
    portENTER_CRITICAL(&s_ready_gate);
    bool value=s_started;
    portEXIT_CRITICAL(&s_ready_gate);
    return value;
}

static uint8_t security(wifi_auth_mode_t mode)
{
    switch(mode) {
    case WIFI_AUTH_OPEN: return 0;
    case WIFI_AUTH_WPA2_PSK: return 1;
    case WIFI_AUTH_WPA3_PSK: return 2;
    case WIFI_AUTH_WPA2_WPA3_PSK: return 3;
    default: return 255;
    }
}
typedef struct { bool up, link, bound, usable, has_ip; } live_netif_t;
static esp_err_t read_live_netif(void *arg)
{
    live_netif_t *out=arg; struct netif *netif=esp_netif_get_netif_impl(s_sta);
    if (!netif) return ESP_FAIL;
    const ip4_addr_t *ip=netif_ip4_addr(netif);
    out->up=netif_is_up(netif); out->link=netif_is_link_up(netif);
    out->bound=dhcp_supplied_address(netif)!=0; out->has_ip=!ip4_addr_isany_val(*ip);
    out->usable=out->has_ip && !ip4_addr_isany_val(*netif_ip4_netmask(netif)) &&
        !ip4_addr_isloopback(ip) && !ip4_addr_islinklocal(ip) && !ip4_addr_ismulticast(ip) &&
        !ip4_addr_isbroadcast_u32(ip4_addr_get_u32(ip),netif);
    return ESP_OK;
}
typedef struct { uint64_t before; bool armed; } observation_start_t;
/* Atomic with lwIP transitions: the live sample and arming happen on TCP/IP
 * thread, while the lock also serializes negative Wi-Fi events. */
static esp_err_t observation_begin(void *arg)
{
    observation_start_t *start=arg;
    live_netif_t live={0};
    if (read_live_netif(&live)!=ESP_OK || !live.up || !live.link || !live.bound || !live.usable)
        return ESP_FAIL;
    portENTER_CRITICAL(&s_station_gate);
    if (s_disconnect_sequence==start->before && s_disconnect_sequence!=UINT64_MAX
#ifdef UN_ADR091_WIFI_TRANSITION_QUALIFY
        && (!s_security.required || (s_security.open && s_security.seen && !s_security.invalid))
#endif
    ) {
        s_observer_invalid=false;
        s_observer_armed=true;
        start->armed=true;
    }
    portEXIT_CRITICAL(&s_station_gate);
    return start->armed ? ESP_OK : ESP_FAIL;
}
/* Only the radio worker touches the SDK radio. Station work advances once per
 * queue turn; no station attempt holds the worker in an observation loop. */
typedef enum { STATION_IDLE, STATION_OBSERVE, STATION_DISCONNECT } station_phase_t;
typedef struct {
    station_phase_t phase;
    real_station_config_t candidate;
    bool configured, failed, cleanup_ok, observer_registered;
    bool disconnect_registered, window_started, window_reported;
    uint64_t window_us, disconnect_deadline, started_us;
    esp_event_handler_instance_t disconnect_handler;
#ifdef UN_ADR091_WIFI_SECURITY_DIAGNOSTICS
    bool security_diag_reported;
#endif
} station_worker_t;
static station_worker_t s_worker;

static void station_finish(void)
{
    station_worker_t *w=&s_worker;
    wifi_config_t cfg={0};
    wifi_ap_record_t ap={0};
    esp_netif_ip_info_t ip={0};
    live_netif_t live={0};
    if (w->configured) {
        if (esp_wifi_sta_get_ap_info(&ap)!=ESP_ERR_WIFI_NOT_CONNECT) w->cleanup_ok=false;
        esp_err_t e=esp_netif_dhcpc_stop(s_sta);
        if(e!=ESP_OK && e!=ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) w->cleanup_ok=false;
        if(esp_netif_set_ip_info(s_sta,&ip)!=ESP_OK) w->cleanup_ok=false;
        if(esp_wifi_set_config(WIFI_IF_STA,&cfg)!=ESP_OK) w->cleanup_ok=false;
        wipe(&cfg,sizeof(cfg));
        if(esp_netif_tcpip_exec(read_live_netif,&live)!=ESP_OK || live.link || live.bound || live.has_ip) w->cleanup_ok=false;
        e=esp_netif_dhcpc_start(s_sta);
        if(e!=ESP_OK && e!=ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED) w->cleanup_ok=false;
    }
    portENTER_CRITICAL(&s_station_gate);
    s_station_status.failed |= w->failed;
    s_station_status.cleanup_ok=w->cleanup_ok;
    s_station_status.finished=true;
    portEXIT_CRITICAL(&s_station_gate);
    ESP_LOGI(TAG,"station cleanup %s",w->cleanup_ok?"complete":"unresolved; restart required");
    wipe(w,sizeof(*w));
}
static void station_cleanup(void)
{
    station_worker_t *w=&s_worker;
    portENTER_CRITICAL(&s_station_gate);
    s_observer_armed=false; s_observer_invalid=true;
#ifdef UN_ADR091_WIFI_TRANSITION_QUALIFY
    security_evidence_close(&s_security);
#endif
    portEXIT_CRITICAL(&s_station_gate);
    if(w->disconnect_registered && esp_event_handler_instance_unregister(WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,w->disconnect_handler)!=ESP_OK) w->cleanup_ok=false;
    if(w->observer_registered && esp_netif_tcpip_exec(observation_remove,NULL)!=ESP_OK) w->cleanup_ok=false;
    w->disconnect_registered=false; w->observer_registered=false;
    wipe(&w->candidate,sizeof(w->candidate));
    if(!w->configured) { station_finish(); return; }
    esp_err_t e=esp_wifi_disconnect();
    if(e!=ESP_OK && e!=ESP_ERR_WIFI_NOT_CONNECT) w->cleanup_ok=false;
    w->disconnect_deadline=(uint64_t)esp_timer_get_time()+5000000u;
    w->phase=STATION_DISCONNECT;
}
static void station_start(void)
{
    station_worker_t *w=&s_worker;
    static wifi_config_t cfg, old;
    wipe(&cfg,sizeof(cfg)); wipe(&old,sizeof(old));
    wifi_ap_record_t ap={0};
    live_netif_t live={0};
    w->cleanup_ok=true;
    portENTER_CRITICAL(&s_station_gate);
    w->candidate=s_station_config; wipe(&s_station_config,sizeof(s_station_config));
    bool stop=s_station_stop;
    portEXIT_CRITICAL(&s_station_gate);
    if(stop) { station_cleanup(); return; }
    if(esp_wifi_get_config(WIFI_IF_STA,&old)!=ESP_OK ||
       esp_wifi_sta_get_ap_info(&ap)!=ESP_ERR_WIFI_NOT_CONNECT ||
       esp_netif_tcpip_exec(read_live_netif,&live)!=ESP_OK || live.up || live.link || live.bound || live.has_ip) {
        w->failed=true; w->cleanup_ok=false; goto failed;
    }
    for(size_t i=0;i<sizeof(old.sta.ssid);i++) if(old.sta.ssid[i]) { w->failed=true; w->cleanup_ok=false; goto failed; }
    for(size_t i=0;i<sizeof(old.sta.password);i++) if(old.sta.password[i]) { w->failed=true; w->cleanup_ok=false; goto failed; }
    if(esp_netif_tcpip_exec(observation_register,NULL)!=ESP_OK) { w->failed=true; goto failed; }
    w->observer_registered=true;
    if(esp_event_handler_instance_register(WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,observation_disconnect,NULL,&w->disconnect_handler)!=ESP_OK) { w->failed=true; goto failed; }
    w->disconnect_registered=true;
    memcpy(cfg.sta.ssid,w->candidate.ssid,w->candidate.ssid_len);
    memcpy(cfg.sta.password,w->candidate.secret,w->candidate.secret_len);
    cfg.sta.threshold.authmode=w->candidate.mode==1?WIFI_AUTH_WPA2_PSK:WIFI_AUTH_WPA3_PSK;
    cfg.sta.pmf_cfg.capable=true; cfg.sta.pmf_cfg.required=w->candidate.mode==2;
    if(w->candidate.mode==2) {
#if CONFIG_ESP_WIFI_ENABLE_WPA3_SAE
        cfg.sta.sae_pwe_h2e=WPA3_SAE_PWE_BOTH;
#else
        w->failed=true; goto failed;
#endif
    }
    cfg.sta.failure_retry_cnt=0; w->configured=true;
    portENTER_CRITICAL(&s_station_gate); stop=s_station_stop; portEXIT_CRITICAL(&s_station_gate);
    if(stop) goto failed;
    if(esp_wifi_set_config(WIFI_IF_STA,&cfg)!=ESP_OK) { w->failed=true; goto failed; }
    wipe(&cfg,sizeof(cfg)); wipe(w->candidate.secret,sizeof(w->candidate.secret));
    portENTER_CRITICAL(&s_station_gate); stop=s_station_stop; portEXIT_CRITICAL(&s_station_gate);
    if(stop) goto failed;
#ifdef UN_ADR091_WIFI_SECURITY_DIAGNOSTICS
    ESP_LOGI(TAG,"R5 request mode=%u",(unsigned)w->candidate.mode);
#endif
#ifdef UN_ADR091_WIFI_TRANSITION_QUALIFY
    portENTER_CRITICAL(&s_station_gate);
    security_evidence_begin(&s_security);
    portEXIT_CRITICAL(&s_station_gate);
#endif
    if(esp_wifi_connect()!=ESP_OK) { w->failed=true; goto failed; }
    wipe(&old,sizeof(old));
    w->phase=STATION_OBSERVE; w->started_us=(uint64_t)esp_timer_get_time();
    ESP_LOGI(TAG,"station connection started");
    return;
failed:
    wipe(&cfg,sizeof(cfg)); wipe(&old,sizeof(old)); station_cleanup();
}
static void station_step(void)
{
    station_worker_t *w=&s_worker;
    if(w->phase==STATION_IDLE) return;
    if(w->phase==STATION_DISCONNECT) {
        wifi_ap_record_t ap={0};
        esp_err_t e=esp_wifi_sta_get_ap_info(&ap);
        if(e==ESP_ERR_WIFI_NOT_CONNECT || (uint64_t)esp_timer_get_time()>=w->disconnect_deadline) station_finish();
        return;
    }
    portENTER_CRITICAL(&s_station_gate);
    bool stop=s_station_stop; uint64_t disconnect_before=s_disconnect_sequence;
#ifdef UN_ADR091_WIFI_TRANSITION_QUALIFY
    bool security_seen_before=s_security.seen;
#endif
    portEXIT_CRITICAL(&s_station_gate);
    if(stop) { station_cleanup(); return; }
    uint64_t sample_start=(uint64_t)esp_timer_get_time();
    wifi_ap_record_t ap={0}; live_netif_t live={0};
    bool matching_ap=esp_wifi_sta_get_ap_info(&ap)==ESP_OK &&
        !memcmp(ap.ssid,w->candidate.ssid,w->candidate.ssid_len) &&
        (w->candidate.ssid_len==32 || !ap.ssid[w->candidate.ssid_len]);
#ifdef UN_ADR091_WIFI_SECURITY_DIAGNOSTICS
    if(matching_ap && !w->security_diag_reported) {
        w->security_diag_reported=true;
        ESP_LOGI(TAG,"R5 ap requested=%u sdk_authmode=%u",
                 (unsigned)w->candidate.mode,(unsigned)ap.authmode);
    }
#endif
#if CONFIG_UN_GATEWAY_DEV_WIFI_PERSISTENCE
    /* Mixed-mode advertisements do not establish the selected AKM. Fail
     * closed: require exact single-mode personal AP + configured threshold,
     * and mandatory PMF for WPA3. No implicit mode downgrade. */
    bool associated=matching_ap &&
        ((w->candidate.mode==1 && ap.authmode==WIFI_AUTH_WPA2_PSK) ||
         (w->candidate.mode==2 && ap.authmode==WIFI_AUTH_WPA3_PSK));
    bool security_pending=false;
#ifdef UN_ADR091_WIFI_TRANSITION_QUALIFY
    /* The RAM configuration requires the WPA3 threshold, SAE support and
     * mandatory PMF. Correlate event mode/SSID/BSSID with live association
     * and a stable nonzero live AID; event AID is not reliable on FC61.
     * Neither event nor AID proves complete driver event provenance. */
    uint16_t security_aid=0;
    bool security_aid_ok=matching_ap && w->candidate.mode==2 &&
        esp_wifi_sta_get_aid(&security_aid)==ESP_OK;
    bool security_first_match=false, security_rejected=false;
    portENTER_CRITICAL(&s_station_gate);
    if(matching_ap && w->candidate.mode==2 && ap.authmode==WIFI_AUTH_WPA2_WPA3_PSK) {
        if(!s_security.required && s_station_status.associated) s_security.invalid=true;
        s_security.required=true;
    }
    if(s_security.required) {
        bool first=!s_security.live_aid;
        station_security_result_t sr=security_evidence_sample(&s_security,security_seen_before,
            matching_ap,&ap,security_aid_ok,security_aid,w->candidate.ssid,
            w->candidate.ssid_len,w->candidate.mode);
        associated=sr==SECURITY_MATCH && disconnect_before==s_disconnect_sequence;
        security_pending=sr==SECURITY_PENDING && !s_station_status.associated &&
            disconnect_before==s_disconnect_sequence;
        security_first_match=first && associated;
        if(!associated && !security_pending) {
            s_observer_invalid=true;
            security_rejected=true;
        }
    }
    portEXIT_CRITICAL(&s_station_gate);
    if(security_first_match) ESP_LOGI(TAG,"R5 transition live evidence matched (owner admission required)");
    if(security_rejected) ESP_LOGW(TAG,"R5 transition live evidence rejected");
#endif
    if(matching_ap && !associated && !security_pending) {
        ESP_LOGW(TAG,"station security evidence unsupported or mismatched");
        w->failed=true;
        portENTER_CRITICAL(&s_station_gate); s_station_status.failed=true; s_observer_invalid=true; portEXIT_CRITICAL(&s_station_gate);
        station_cleanup(); return;
    }
#else
    bool associated=matching_ap &&
        ((w->candidate.mode==1 && (ap.authmode==WIFI_AUTH_WPA2_PSK || ap.authmode==WIFI_AUTH_WPA2_WPA3_PSK)) ||
         (w->candidate.mode==2 && (ap.authmode==WIFI_AUTH_WPA3_PSK || ap.authmode==WIFI_AUTH_WPA2_WPA3_PSK)));
#endif
    bool ip_ready=associated && esp_netif_tcpip_exec(read_live_netif,&live)==ESP_OK && live.up && live.link && live.bound && live.usable;
    if(ip_ready && !w->window_started) {
        observation_start_t start={.before=disconnect_before};
        if(esp_netif_tcpip_exec(observation_begin,&start)==ESP_OK && start.armed) {
            w->window_us=(uint64_t)esp_timer_get_time(); w->window_started=true;
            ESP_LOGI(TAG,"station observation window started");
        }
    }
    uint64_t sample_end=(uint64_t)esp_timer_get_time();
    portENTER_CRITICAL(&s_station_gate);
#ifdef UN_ADR091_WIFI_TRANSITION_QUALIFY
    /* Recheck under the same gate that publishes the sample. A callback
     * racing the AP/AID/IP observations cannot publish stale evidence. */
    if(s_security.required && (associated || ip_ready) &&
       (disconnect_before!=s_disconnect_sequence ||
        security_evidence_sample(&s_security,security_seen_before,matching_ap,&ap,
            security_aid_ok,security_aid,w->candidate.ssid,
            w->candidate.ssid_len,w->candidate.mode)!=SECURITY_MATCH)) {
        associated=false;
        ip_ready=false;
        s_observer_invalid=true;
    }
#endif
    bool maintenance=s_station_status.maintenance;
    bool was_assoc=s_station_status.associated, was_ip=s_station_status.ip_ready;
    if(associated) s_station_status.associated=true;
    if(ip_ready && w->window_started && s_observer_armed) s_station_status.ip_ready=true;
    if(w->window_started && !maintenance &&
       (sample_end<sample_start || sample_end-sample_start>OBSERVATION_MAX_GAP_US ||
        (s_sample_start_us && (sample_start<s_sample_start_us ||
         sample_start-s_sample_start_us>OBSERVATION_MAX_GAP_US)))) s_observer_invalid=true;
    if((was_assoc && !associated) || (was_ip && !ip_ready)) s_observer_invalid=true;
    if(ip_ready && w->window_started && s_observer_armed && !s_observer_invalid) {
        s_observed_since_us=w->window_us;
        s_sample_start_us=sample_start;
        s_sample_end_us=sample_end;
    }
    bool invalid=s_observer_invalid;
    if(invalid) s_station_status.failed=true;
    portEXIT_CRITICAL(&s_station_gate);
    if(maintenance && !ip_ready && (uint64_t)esp_timer_get_time()-w->started_us>=15000000u) { w->failed=true; station_cleanup(); return; }
    if(invalid || (was_assoc && !associated) || (was_ip && !ip_ready)) {
        ESP_LOGW(TAG,"station observation invalidated"); w->failed=true; station_cleanup(); return;
    }
    if(w->window_started && !w->window_reported && (uint64_t)esp_timer_get_time()-w->window_us>=5000000u) {
        ESP_LOGI(TAG,"station observation window completed (owner admission required)"); w->window_reported=true;
    }
}

/* A failed SDK scan or result handoff leaves radio reuse unproven. Retire any
 * queued secret and block all further submissions until a controlled restart. */
static void radio_fence(void)
{
    portENTER_CRITICAL(&s_station_gate);
    s_radio_fenced=true;
    wipe(&s_station_config,sizeof(s_station_config));
    if(s_station_busy) {
        s_station_status.failed=true;
        s_station_status.finished=true;
        s_station_status.cleanup_ok=false;
    }
    portEXIT_CRITICAL(&s_station_gate);
}

static bool reset_worker_step(void)
{
    portENTER_CRITICAL(&s_station_gate);
    bool resetting=s_reset_requested;
    portEXIT_CRITICAL(&s_station_gate);
    if (!resetting) return false;
    if (s_worker.phase==STATION_OBSERVE) station_cleanup();
    else if (s_worker.phase==STATION_DISCONNECT) station_step();
    portENTER_CRITICAL(&s_station_gate);
    uint32_t before=s_submit_serial;
    portEXIT_CRITICAL(&s_station_gate);
    radio_job_t dropped;
    real_scan_result_t old_result;
    while (xQueueReceive(s_jobs,&dropped,0)==pdTRUE)
        wipe(&dropped,sizeof(dropped));
    while (xQueueReceive(s_results,&old_result,0)==pdTRUE)
        wipe(&old_result,sizeof(old_result));
    if (s_worker.phase==STATION_IDLE) {
        portENTER_CRITICAL(&s_station_gate);
        if (!s_submit_inflight && before==s_submit_serial) {
            s_reset_failed |= s_station_busy && s_station_status.finished &&
                              !s_station_status.cleanup_ok;
            wipe(&s_station_config,sizeof(s_station_config));
            s_station_busy=false;
            memset(&s_station_status,0,sizeof(s_station_status));
            s_reset_quiescent=true;
        }
        portEXIT_CRITICAL(&s_station_gate);
    }
    return true;
}

static void scan_worker(void *unused)
{
    (void)unused;
    BLE_STACK_DIAG("scan_worker_start","wifi_scan");
    for (;;) {
        if (reset_worker_step()) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        real_scan_result_t out={0};
        radio_job_t job;
        if(xQueueReceive(s_jobs,&job,pdMS_TO_TICKS(250))!=pdTRUE) { station_step(); continue; }
        if(job.station) { station_start(); continue; }
        out.token=job.scan;
        wifi_scan_config_t config={0};
        config.show_hidden=true;
        config.scan_type=WIFI_SCAN_TYPE_ACTIVE;
        /* Use the IDF defaults required when Bluetooth is enabled. */
        config.scan_time.active.min=WIFI_ACTIVE_SCAN_MIN_DEFAULT_TIME;
        config.scan_time.active.max=WIFI_ACTIVE_SCAN_MAX_DEFAULT_TIME;
        BLE_STACK_DIAG("scan_before","wifi_scan");
        esp_err_t err=esp_wifi_scan_start(&config,true);
        if(err!=ESP_OK) {
            /* A failed blocking scan does not prove radio quiescence. Retain
             * owner exclusion permanently; do not invent a completion. */
            ESP_LOGE(TAG,"scan failed (%s); restart required",esp_err_to_name(err));
            (void)esp_wifi_clear_ap_list();
            radio_fence();
            vTaskDelete(NULL);
            return;
        }
        uint16_t total=0;
        err=esp_wifi_scan_get_ap_num(&total);
        if(err!=ESP_OK) {
            ESP_LOGE(TAG,"scan count failed (%s); restart required",esp_err_to_name(err));
            (void)esp_wifi_clear_ap_list();
            radio_fence();
            vTaskDelete(NULL);
            return;
        }
        uint16_t count=total<8u?total:8u;
        if(count) err=esp_wifi_scan_get_ap_records(&count,s_records);
        else err=esp_wifi_clear_ap_list();
        if(err!=ESP_OK || count>8u || count>total) {
            ESP_LOGE(TAG,"scan result cleanup or bounds failed (%s); restart required",esp_err_to_name(err));
            (void)esp_wifi_clear_ap_list();
            radio_fence();
            vTaskDelete(NULL);
            return;
        }
        out.count=(uint8_t)count; out.truncated=total>count;
        for(unsigned i=0;i<count;i++) {
            size_t n=0; while(n<32u && s_records[i].ssid[n]) n++;
            out.entries[i].ssid_len=(uint8_t)n;
            out.entries[i].security=security(s_records[i].authmode);
            out.entries[i].rssi=s_records[i].rssi;
            out.entries[i].channel=s_records[i].primary;
            memcpy(out.entries[i].ssid,s_records[i].ssid,n);
        }
        memset(s_records,0,sizeof(s_records));
        BLE_STACK_DIAG("scan_after","wifi_scan");
        /* One outstanding owner job; block only this worker if the owner is
         * delayed, retaining the token and all exclusion until delivery. */
        if(xQueueSend(s_results,&out,0)!=pdTRUE) {
            ESP_LOGE(TAG,"result delivery failed; restart required");
            radio_fence(); vTaskDelete(NULL); return;
        }
    }
}
bool real_scan_start(void)
{
    portENTER_CRITICAL(&s_station_gate);
    if(s_radio_life!=RADIO_NOT_STARTED || s_reset_requested) {
        portEXIT_CRITICAL(&s_station_gate); return false;
    }
    s_radio_life=RADIO_STARTING;
    portEXIT_CRITICAL(&s_station_gate);
    /* The canonical Thread startup already initialized esp_netif and the
     * default event loop. Never use legacy helper, reconnect or saved config. */
    s_sta=esp_netif_create_default_wifi_sta();
    if(!s_sta) goto startup_failed;
    wifi_init_config_t config=WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err=esp_wifi_init(&config);
    if(err==ESP_OK) err=esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if(err==ESP_OK) err=esp_wifi_set_mode(WIFI_MODE_STA);
    if(err==ESP_OK) err=esp_wifi_start();
    if(err!=ESP_OK) { ESP_LOGE(TAG,"Wi-Fi startup failed: %s",esp_err_to_name(err)); goto startup_failed; }
#ifdef UN_ADR091_WIFI_SECURITY_DIAGNOSTICS
    /* Process-lifetime observer. Registration is mandatory only when
     * transition evidence qualification is enabled. */
    esp_err_t diag_err=esp_event_handler_register(WIFI_EVENT,WIFI_EVENT_STA_CONNECTED,
                                                   security_diagnostic_connected,NULL);
    ESP_LOGI(TAG,"R5 connected observer result=%d",(int)diag_err);
#ifdef UN_ADR091_WIFI_TRANSITION_QUALIFY
    if(diag_err!=ESP_OK) goto startup_failed;
#endif
#endif
    s_jobs=xQueueCreate(1u,sizeof(radio_job_t));
    s_results=xQueueCreate(1u,sizeof(real_scan_result_t));
    if(!s_jobs || !s_results) goto startup_failed;
    if(xTaskCreate(scan_worker,"adr091_scan",REAL_SCAN_WORKER_STACK_BYTES,NULL,4,NULL)!=pdPASS) goto startup_failed;
    portENTER_CRITICAL(&s_ready_gate);
    s_started=true;
    portEXIT_CRITICAL(&s_ready_gate);
    portENTER_CRITICAL(&s_station_gate);
    s_radio_life=RADIO_ACTIVE;
    portEXIT_CRITICAL(&s_station_gate);
    BLE_STACK_DIAG("scan_radio_started","app_main");
    ESP_LOGI(TAG,"DEV scan-only Wi-Fi started; driver storage RAM");
    return true;
startup_failed:
    portENTER_CRITICAL(&s_station_gate);
    s_radio_life=RADIO_FAILED;
    s_radio_fenced=true;
    portEXIT_CRITICAL(&s_station_gate);
    return false;
}

real_reset_start_t real_radio_reset_begin(void)
{
    portENTER_CRITICAL(&s_station_gate);
    s_radio_fenced=true;
    s_reset_requested=true;
    s_station_stop=true;
    radio_life_t life=s_radio_life;
    if (life==RADIO_NOT_STARTED) s_reset_quiescent=true;
    portEXIT_CRITICAL(&s_station_gate);
    if (life==RADIO_NOT_STARTED) return REAL_RESET_ABSENT;
    if (life==RADIO_STARTING) return REAL_RESET_WAIT;
    return life==RADIO_ACTIVE ? REAL_RESET_ACTIVE : REAL_RESET_FAILED;
}
bool real_radio_reset_quiescent(void)
{
    portENTER_CRITICAL(&s_station_gate);
    bool done=s_reset_requested && s_reset_quiescent;
    portEXIT_CRITICAL(&s_station_gate);
    return done;
}
bool real_radio_reset_failed(void)
{
    portENTER_CRITICAL(&s_station_gate);
    bool failed=s_reset_failed;
    portEXIT_CRITICAL(&s_station_gate);
    return failed;
}
static bool reset_driver_init(void *unused)
{
    (void)unused;
    wifi_init_config_t init=WIFI_INIT_CONFIG_DEFAULT();
    return esp_wifi_init(&init)==ESP_OK;
}
static bool reset_driver_stop(void *unused)
{ (void)unused; return esp_wifi_stop()==ESP_OK; }
static bool reset_driver_flash(void *unused)
{ (void)unused; return esp_wifi_set_storage(WIFI_STORAGE_FLASH)==ESP_OK; }
static bool reset_driver_restore(void *unused)
{ (void)unused; return esp_wifi_restore()==ESP_OK; }
static bool reset_driver_deinit(void *unused)
{ (void)unused; return esp_wifi_deinit()==ESP_OK; }
static bool reset_driver_read(void *unused,uint8_t ssid[32],uint8_t password[64])
{
    (void)unused;
    wifi_config_t config={0};
    bool ok=esp_wifi_get_config(WIFI_IF_STA,&config)==ESP_OK;
    if(ok) {
        memcpy(ssid,config.sta.ssid,32u);
        memcpy(password,config.sta.password,64u);
    }
    wipe(&config,sizeof(config));
    return ok;
}
bool real_radio_reset_driver(void)
{
    /* No radio worker may use the SDK after its quiescence acknowledgement.
     * Early reset boot initializes the driver without starting it. */
    portENTER_CRITICAL(&s_station_gate);
    radio_life_t life=s_radio_life;
    bool allowed=s_reset_requested && s_reset_quiescent && !s_reset_failed &&
                 !s_submit_inflight && (life==RADIO_ACTIVE || life==RADIO_NOT_STARTED);
    portEXIT_CRITICAL(&s_station_gate);
    if (!allowed) return false;
    bool active=life==RADIO_ACTIVE;
    const wifi_reset_driver_ops_t ops={NULL,reset_driver_init,reset_driver_stop,
        reset_driver_flash,reset_driver_restore,reset_driver_deinit,reset_driver_read};
    /* Reset leaves the driver stopped/uninitialized. Normal startup reapplies
     * RAM-only storage and STA mode in real_scan_start(). */
    return wifi_reset_driver_cleanup(&ops,active);
}
bool real_scan_submit(real_scan_token_t token)
{
    radio_job_t job={.station=false,.scan=token};
    if (!ready() || !token.epoch || !token.serial) return false;
    portENTER_CRITICAL(&s_station_gate);
    bool admitted=!s_radio_fenced && s_radio_life==RADIO_ACTIVE &&
        !(s_station_busy && !(s_station_status.maintenance && s_station_status.ip_ready &&
                              !s_station_status.failed && !s_station_status.finished));
    if (admitted) ++s_submit_inflight;
    portEXIT_CRITICAL(&s_station_gate);
    if (!admitted) return false;
    bool sent=xQueueSend(s_jobs,&job,0)==pdTRUE;
    portENTER_CRITICAL(&s_station_gate);
    ++s_submit_serial;
    --s_submit_inflight;
    portEXIT_CRITICAL(&s_station_gate);
    return sent;
}
bool real_scan_receive(real_scan_result_t *out)
{
    return ready() && out && xQueueReceive(s_results,out,0)==pdTRUE;
}

static bool submit_station(real_station_token_t token,const real_station_config_t *config,bool maintenance)
{
    if(!ready() || !config || (!maintenance && (!token.epoch || !token.ticket)) || !config->ssid_len || config->ssid_len>32 || config->secret_len<8 || config->secret_len>63 || (config->mode!=1 && config->mode!=2)) return false;
    portENTER_CRITICAL(&s_station_gate);
    if(s_station_busy || s_radio_fenced || s_radio_life!=RADIO_ACTIVE) { portEXIT_CRITICAL(&s_station_gate); return false; }
    ++s_submit_inflight;
    s_station_busy=true; s_station_stop=false; s_observer_armed=false; s_observer_invalid=false;
    s_observed_since_us=0; s_sample_start_us=0; s_sample_end_us=0;
    s_final_request_us=0; s_validation_published=false;
    s_station_status=(real_station_status_t){.token=token,.maintenance=maintenance}; s_station_config=*config;
    portEXIT_CRITICAL(&s_station_gate);
    radio_job_t job={.station=true};
    bool sent=xQueueSend(s_jobs,&job,0)==pdTRUE;
    portENTER_CRITICAL(&s_station_gate);
    ++s_submit_serial;
    --s_submit_inflight;
    if(!sent) { wipe(&s_station_config,sizeof(s_station_config)); s_station_busy=false; }
    portEXIT_CRITICAL(&s_station_gate);
    return sent;
}
bool real_station_submit(real_station_token_t token,const real_station_config_t *config)
{ return submit_station(token,config,false); }
bool real_station_submit_committed(const real_station_config_t *config)
{ return submit_station((real_station_token_t){0},config,true); }
void real_station_stop_committed(void)
{
    portENTER_CRITICAL(&s_station_gate);
    if(s_station_busy && s_station_status.maintenance) s_station_stop=true;
    portEXIT_CRITICAL(&s_station_gate);
}
bool real_station_release_committed(void)
{
    portENTER_CRITICAL(&s_station_gate);
    bool ok=s_station_busy && s_station_status.maintenance && s_station_status.finished && s_station_status.cleanup_ok;
    if(ok) { s_station_busy=false; memset(&s_station_status,0,sizeof(s_station_status)); }
    portEXIT_CRITICAL(&s_station_gate);
    return ok;
}

/* Lock order: carrier/P2 -> station gate -> native owner CAS.
 * Worker and netif/event callbacks take only the station gate. Only the documented lock-free esp_timer_get_time clock read and
 * owner atomics run under this lock; no radio/TCPIP/BLE/storage calls. The completion reservation
 * does not grant persistence authority. */
static bool evidence_identity(real_station_token_t token)
{
    return s_station_busy && !s_station_status.maintenance &&
           same_station(token,s_station_status.token) && !s_station_stop &&
           !s_radio_fenced && !s_station_status.failed && !s_station_status.finished &&
           s_observer_armed && !s_observer_invalid && s_station_status.ip_ready;
}
static bool evidence_fresh(uint64_t now_us)
{
    return s_sample_end_us && now_us>=s_sample_end_us &&
           now_us-s_sample_end_us<=OBSERVATION_MAX_GAP_US;
}
bool real_station_publish_validation(real_station_token_t token, uint64_t stable_ms,
    uint64_t started_ms, bool (*publish)(void *), void *arg)
{
    if(!publish) return false;
    portENTER_CRITICAL(&s_station_gate);
    uint64_t t=(uint64_t)esp_timer_get_time();
    bool ok=evidence_identity(token) && evidence_fresh(t) &&
        s_observed_since_us && s_sample_start_us>=s_observed_since_us &&
        s_sample_start_us-s_observed_since_us>=OBSERVATION_WINDOW_US &&
        s_sample_start_us/1000u>=stable_ms && s_sample_start_us/1000u-stable_ms>=5000u &&
        t/1000u>=started_ms && t/1000u-started_ms<45000u;
    if(ok && publish(arg)) s_validation_published=true;
    else ok=false;
    portEXIT_CRITICAL(&s_station_gate);
    return ok;
}
real_promotion_result_t real_station_guard_promotion(real_station_token_t token,
    bool (*admit)(void *), void *arg)
{
    if(!admit) return REAL_PROMOTION_INVALID;
    real_promotion_result_t result=REAL_PROMOTION_WAIT;
    portENTER_CRITICAL(&s_station_gate);
    uint64_t t=(uint64_t)esp_timer_get_time();
    if(!evidence_identity(token) || !s_validation_published || !s_sample_end_us)
        result=REAL_PROMOTION_INVALID;
    else if(t>=s_sample_end_us && !evidence_fresh(t)) {
        s_observer_invalid=true; result=REAL_PROMOTION_INVALID;
    } else if(!s_final_request_us) {
        /* Require a new live sample started after owner consideration. */
        s_final_request_us=t ? t : 1u;
    } else if(evidence_fresh(t) && s_sample_start_us>=s_final_request_us) {
        /* The existing owner CAS is the sole irreversible point. Negative
         * observations serialize against it on this station gate. */
        result=admit(arg) ? REAL_PROMOTION_ADMITTED : REAL_PROMOTION_CONTENDED;
    }
    portEXIT_CRITICAL(&s_station_gate);
    return result;
}
bool real_station_status(real_station_status_t *out)
{
    if(!out) return false;
    portENTER_CRITICAL(&s_station_gate);
    uint64_t t=(uint64_t)esp_timer_get_time();
    bool busy=s_station_busy;
    if(busy) {
        if(!s_station_status.maintenance && s_observer_armed && s_sample_end_us &&
           t>=s_sample_end_us && !evidence_fresh(t)) s_observer_invalid=true;
        *out=s_station_status; out->failed |= s_observer_invalid || s_station_stop;
    }
    portEXIT_CRITICAL(&s_station_gate);
    return busy;
}
bool real_station_promote(real_station_token_t token)
{
    portENTER_CRITICAL(&s_station_gate);
    bool ok=s_station_busy && !s_station_status.maintenance &&
        same_station(token,s_station_status.token) && !s_station_stop &&
        !s_station_status.failed && !s_station_status.finished &&
        !s_observer_invalid && s_station_status.ip_ready;
    if(ok) {
        s_station_status.maintenance=true;
        memset(&s_station_status.token,0,sizeof(s_station_status.token));
    }
    portEXIT_CRITICAL(&s_station_gate);
    return ok;
}
void real_station_stop(real_station_token_t token)
{
    portENTER_CRITICAL(&s_station_gate);
    if(s_station_busy && !s_station_status.maintenance && same_station(token,s_station_status.token)) s_station_stop=true;
    portEXIT_CRITICAL(&s_station_gate);
}
bool real_station_release(real_station_token_t token)
{
    portENTER_CRITICAL(&s_station_gate);
    bool ok=s_station_busy && !s_station_status.maintenance && same_station(token,s_station_status.token) && s_station_status.finished && s_station_status.cleanup_ok;
    if(ok) { s_station_busy=false; memset(&s_station_status,0,sizeof(s_station_status)); }
    portEXIT_CRITICAL(&s_station_gate);
    return ok;
}
