#include "wifi_real_scan.h"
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

#if !CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN || CONFIG_ESP_WIFI_NVS_ENABLED || CONFIG_OPENTHREAD_CLI_WIFI || CONFIG_UN_GATEWAY_DEV_P4_AUTH_PREPARE
#error "Real scan requires the development profile, disabled Wi-Fi NVS, legacy Wi-Fi CLI, and P4 preparation"
#endif
#define REAL_SCAN_WORKER_STACK_BYTES 4096u
static const char *TAG="adr091_real_scan";
typedef struct { bool station; real_scan_token_t scan; } radio_job_t;
static QueueHandle_t s_jobs, s_results;
static portMUX_TYPE s_station_gate=portMUX_INITIALIZER_UNLOCKED;
static real_station_config_t s_station_config;
static real_station_status_t s_station_status;
static bool s_station_busy, s_station_stop;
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
    if (s_observer_armed) s_observer_invalid=true;
    portEXIT_CRITICAL(&s_station_gate);
}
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
    if (s_disconnect_sequence==start->before && s_disconnect_sequence!=UINT64_MAX) {
        s_observer_invalid=false;
        s_observer_armed=true;
        start->armed=true;
    }
    portEXIT_CRITICAL(&s_station_gate);
    return start->armed ? ESP_OK : ESP_FAIL;
}
/* Only this worker touches the SDK radio. Shared status contains no secrets. */
static void station_worker(void)
{
    static real_station_config_t candidate;
    static wifi_config_t cfg, old;
    wifi_ap_record_t ap={0}; esp_netif_ip_info_t ip={0};
    live_netif_t live={0}; bool configured=false, failed=false, cleanup=true;
    bool observer_registered=false, disconnect_registered=false, window_started=false, window_reported=false;
    uint64_t window_us=0;
    esp_event_handler_instance_t disconnect_handler=NULL;
    portENTER_CRITICAL(&s_station_gate);
    candidate=s_station_config; wipe(&s_station_config,sizeof(s_station_config));
    portEXIT_CRITICAL(&s_station_gate);
    ESP_LOGI(TAG,"station phase=baseline");
    if (esp_wifi_get_config(WIFI_IF_STA,&old)!=ESP_OK ||
        esp_wifi_sta_get_ap_info(&ap)!=ESP_ERR_WIFI_NOT_CONNECT ||
        esp_netif_tcpip_exec(read_live_netif,&live)!=ESP_OK || live.up || live.link || live.bound || live.has_ip) {
        failed=true; cleanup=false; goto cleanup;
    }
    for (size_t i=0;i<sizeof(old.sta.ssid);i++) if(old.sta.ssid[i]) { failed=true; cleanup=false; goto cleanup; }
    for (size_t i=0;i<sizeof(old.sta.password);i++) if(old.sta.password[i]) { failed=true; cleanup=false; goto cleanup; }
    if (esp_netif_tcpip_exec(observation_register,NULL)!=ESP_OK) { failed=true; goto cleanup; }
    observer_registered=true;
    if (esp_event_handler_instance_register(WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,
            observation_disconnect,NULL,&disconnect_handler)!=ESP_OK) { failed=true; goto cleanup; }
    disconnect_registered=true;
    memcpy(cfg.sta.ssid,candidate.ssid,candidate.ssid_len);
    memcpy(cfg.sta.password,candidate.secret,candidate.secret_len);
    cfg.sta.threshold.authmode=candidate.mode==1 ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_WPA3_PSK;
    cfg.sta.pmf_cfg.capable=true; cfg.sta.pmf_cfg.required=candidate.mode==2;
    cfg.sta.failure_retry_cnt=0; configured=true;
    bool stopped;
    portENTER_CRITICAL(&s_station_gate); stopped=s_station_stop; portEXIT_CRITICAL(&s_station_gate);
    if(stopped) goto cleanup;
    if (esp_wifi_set_config(WIFI_IF_STA,&cfg)!=ESP_OK) { failed=true; goto cleanup; }
    wipe(&cfg,sizeof(cfg)); wipe(candidate.secret,sizeof(candidate.secret));
    portENTER_CRITICAL(&s_station_gate); stopped=s_station_stop; portEXIT_CRITICAL(&s_station_gate);
    if(stopped) goto cleanup;
    if (esp_wifi_connect()!=ESP_OK) { failed=true; goto cleanup; }
    ESP_LOGI(TAG,"station connection started"); BLE_STACK_DIAG("station_start","wifi_scan");
    for (;;) {
        bool stop; portENTER_CRITICAL(&s_station_gate); stop=s_station_stop; portEXIT_CRITICAL(&s_station_gate);
        if(stop) break;
        uint64_t disconnect_before;
        portENTER_CRITICAL(&s_station_gate); disconnect_before=s_disconnect_sequence; portEXIT_CRITICAL(&s_station_gate);
        bool associated=esp_wifi_sta_get_ap_info(&ap)==ESP_OK &&
            !memcmp(ap.ssid,candidate.ssid,candidate.ssid_len) &&
            (candidate.ssid_len==32 || !ap.ssid[candidate.ssid_len]) &&
            ((candidate.mode==1 && (ap.authmode==WIFI_AUTH_WPA2_PSK || ap.authmode==WIFI_AUTH_WPA2_WPA3_PSK)) ||
             (candidate.mode==2 && (ap.authmode==WIFI_AUTH_WPA3_PSK || ap.authmode==WIFI_AUTH_WPA2_WPA3_PSK)));
        memset(&live,0,sizeof(live));
        bool ready=associated && esp_netif_tcpip_exec(read_live_netif,&live)==ESP_OK &&
                   live.up && live.link && live.bound && live.usable;
        if (ready && !window_started) {
            observation_start_t start={.before=disconnect_before};
            if (esp_netif_tcpip_exec(observation_begin,&start)==ESP_OK && start.armed) {
                window_us=(uint64_t)esp_timer_get_time();
                window_started=true;
                ESP_LOGI(TAG,"station observation window started");
            }
        }
        portENTER_CRITICAL(&s_station_gate);
        bool invalid=s_observer_invalid;
        bool was_assoc=s_station_status.associated, was_ip=s_station_status.ip_ready;
        if (associated) s_station_status.associated=true;
        if (ready) s_station_status.ip_ready=true;
        if (invalid || (was_assoc && !associated) || (was_ip && !ready)) s_station_status.failed=true;
        portEXIT_CRITICAL(&s_station_gate);
        if (associated && !was_assoc) ESP_LOGI(TAG,"station associated AP matched");
        if (ready && !was_ip) { ESP_LOGI(TAG,"station DHCP bound; usable IPv4 observed"); BLE_STACK_DIAG("station_ip","wifi_scan"); }
        if (invalid || (was_assoc && !associated) || (was_ip && !ready)) {
            ESP_LOGW(TAG,"station observation invalidated"); failed=true; break;
        }
        if (window_started && !window_reported && (uint64_t)esp_timer_get_time()-window_us>=5000000u) {
            /* Diagnostic only. This is never owner validation or permission to
             * promote; delayed driver events remain an unresolved boundary. */
            ESP_LOGI(TAG,"station observation window completed; promotion remains disabled");
            window_reported=true;
        }
        vTaskDelay(pdMS_TO_TICKS(250));
    }
cleanup:
    ESP_LOGI(TAG,"station cleanup started");
    portENTER_CRITICAL(&s_station_gate); s_observer_armed=false; portEXIT_CRITICAL(&s_station_gate);
    if (disconnect_registered && esp_event_handler_instance_unregister(WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,disconnect_handler)!=ESP_OK) cleanup=false;
    if (observer_registered && esp_netif_tcpip_exec(observation_remove,NULL)!=ESP_OK) cleanup=false;
    wipe(&candidate,sizeof(candidate)); wipe(&cfg,sizeof(cfg)); wipe(&old,sizeof(old));
    if (configured) {
        esp_err_t e=esp_wifi_disconnect();
        if(e!=ESP_OK && e!=ESP_ERR_WIFI_NOT_CONNECT) cleanup=false;
        uint64_t deadline=(uint64_t)esp_timer_get_time()+5000000u;
        while ((uint64_t)esp_timer_get_time()<deadline && esp_wifi_sta_get_ap_info(&ap)==ESP_OK) vTaskDelay(pdMS_TO_TICKS(100));
        if(esp_wifi_sta_get_ap_info(&ap)!=ESP_ERR_WIFI_NOT_CONNECT) cleanup=false;
        e=esp_netif_dhcpc_stop(s_sta);
        if(e!=ESP_OK && e!=ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) cleanup=false;
        memset(&ip,0,sizeof(ip)); if(esp_netif_set_ip_info(s_sta,&ip)!=ESP_OK) cleanup=false;
        memset(&cfg,0,sizeof(cfg)); if(esp_wifi_set_config(WIFI_IF_STA,&cfg)!=ESP_OK) cleanup=false;
        wipe(&cfg,sizeof(cfg));
        memset(&live,0,sizeof(live));
        if(esp_netif_tcpip_exec(read_live_netif,&live)!=ESP_OK || live.link || live.bound || live.has_ip) cleanup=false;
        e=esp_netif_dhcpc_start(s_sta);
        if(e!=ESP_OK && e!=ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED) cleanup=false;
    }
    portENTER_CRITICAL(&s_station_gate);
    s_station_status.failed |= failed; s_station_status.cleanup_ok=cleanup;
    s_station_status.finished=true;
    portEXIT_CRITICAL(&s_station_gate);
    ESP_LOGI(TAG,"station cleanup %s",cleanup?"complete":"unresolved; restart required");
    BLE_STACK_DIAG("station_cleanup","wifi_scan");
}

static void scan_worker(void *unused)
{
    (void)unused;
    BLE_STACK_DIAG("scan_worker_start","wifi_scan");
    for (;;) {
        real_scan_result_t out={0};
        radio_job_t job;
        if(xQueueReceive(s_jobs,&job,portMAX_DELAY)!=pdTRUE) continue;
        if(job.station) { station_worker(); continue; }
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
            vTaskDelete(NULL);
            return;
        }
        uint16_t total=0;
        err=esp_wifi_scan_get_ap_num(&total);
        if(err!=ESP_OK) {
            ESP_LOGE(TAG,"scan count failed (%s); restart required",esp_err_to_name(err));
            (void)esp_wifi_clear_ap_list();
            vTaskDelete(NULL);
            return;
        }
        uint16_t count=total<8u?total:8u;
        if(count) err=esp_wifi_scan_get_ap_records(&count,s_records);
        else err=esp_wifi_clear_ap_list();
        if(err!=ESP_OK || count>8u || count>total) {
            ESP_LOGE(TAG,"scan result cleanup or bounds failed (%s); restart required",esp_err_to_name(err));
            (void)esp_wifi_clear_ap_list();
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
        if(xQueueSend(s_results,&out,portMAX_DELAY)!=pdTRUE) {
            ESP_LOGE(TAG,"result delivery failed; restart required");
            vTaskDelete(NULL); return;
        }
    }
}
bool real_scan_start(void)
{
    if(ready()) return false;
    /* The canonical Thread startup already initialized esp_netif and the
     * default event loop. Never use legacy helper, reconnect or saved config. */
    s_sta=esp_netif_create_default_wifi_sta();
    if(!s_sta) return false;
    wifi_init_config_t config=WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err=esp_wifi_init(&config);
    if(err==ESP_OK) err=esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if(err==ESP_OK) err=esp_wifi_set_mode(WIFI_MODE_STA);
    if(err==ESP_OK) err=esp_wifi_start();
    if(err!=ESP_OK) { ESP_LOGE(TAG,"Wi-Fi startup failed: %s",esp_err_to_name(err)); return false; }
    s_jobs=xQueueCreate(1u,sizeof(radio_job_t));
    s_results=xQueueCreate(1u,sizeof(real_scan_result_t));
    if(!s_jobs || !s_results) return false;
    if(xTaskCreate(scan_worker,"adr091_scan",REAL_SCAN_WORKER_STACK_BYTES,NULL,4,NULL)!=pdPASS) return false;
    portENTER_CRITICAL(&s_ready_gate);
    s_started=true;
    portEXIT_CRITICAL(&s_ready_gate);
    BLE_STACK_DIAG("scan_radio_started","app_main");
    ESP_LOGI(TAG,"DEV scan-only Wi-Fi started; driver storage RAM");
    return true;
}
bool real_scan_submit(real_scan_token_t token)
{
    radio_job_t job={.station=false,.scan=token};
    portENTER_CRITICAL(&s_station_gate); bool busy=s_station_busy; portEXIT_CRITICAL(&s_station_gate);
    return !busy && ready() && token.epoch && token.serial && xQueueSend(s_jobs,&job,0)==pdTRUE;
}
bool real_scan_receive(real_scan_result_t *out)
{
    return ready() && out && xQueueReceive(s_results,out,0)==pdTRUE;
}

bool real_station_submit(real_station_token_t token,const real_station_config_t *config)
{
    if(!ready() || !config || !token.epoch || !token.ticket || !config->ssid_len || config->ssid_len>32 || config->secret_len<8 || config->secret_len>63 || (config->mode!=1 && config->mode!=2)) return false;
    portENTER_CRITICAL(&s_station_gate);
    if(s_station_busy) { portEXIT_CRITICAL(&s_station_gate); return false; }
    s_station_busy=true; s_station_stop=false; s_observer_armed=false; s_observer_invalid=false; s_station_status=(real_station_status_t){.token=token}; s_station_config=*config;
    portEXIT_CRITICAL(&s_station_gate);
    radio_job_t job={.station=true};
    if(xQueueSend(s_jobs,&job,0)==pdTRUE) return true;
    portENTER_CRITICAL(&s_station_gate); wipe(&s_station_config,sizeof(s_station_config)); s_station_busy=false; portEXIT_CRITICAL(&s_station_gate);
    return false;
}
bool real_station_status(real_station_status_t *out)
{
    if(!out) return false;
    portENTER_CRITICAL(&s_station_gate); bool busy=s_station_busy; if(busy) *out=s_station_status; portEXIT_CRITICAL(&s_station_gate);
    return busy;
}
void real_station_stop(real_station_token_t token)
{
    portENTER_CRITICAL(&s_station_gate);
    if(s_station_busy && same_station(token,s_station_status.token)) s_station_stop=true;
    portEXIT_CRITICAL(&s_station_gate);
}
bool real_station_release(real_station_token_t token)
{
    portENTER_CRITICAL(&s_station_gate);
    bool ok=s_station_busy && same_station(token,s_station_status.token) && s_station_status.finished && s_station_status.cleanup_ok;
    if(ok) { s_station_busy=false; memset(&s_station_status,0,sizeof(s_station_status)); }
    portEXIT_CRITICAL(&s_station_gate);
    return ok;
}
