#include "wifi_real_scan.h"
#include "ble_stack_diagnostics.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_log.h"
#if CONFIG_UN_GATEWAY_DEV_WIFI_STATION_FIXTURE
#include "station_lab_fixture.h"
#include "station_fixture_policy.h"
#include "esp_event.h"
#include "esp_timer.h"
#include "esp_netif_net_stack.h"
#include "lwip/netif.h"
#include "lwip/dhcp.h"
#include "lwip/ip4_addr.h"
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include <string.h>

#if !CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN || CONFIG_ESP_WIFI_NVS_ENABLED || CONFIG_OPENTHREAD_CLI_WIFI || CONFIG_UN_GATEWAY_DEV_P4_AUTH_PREPARE
#error "Real scan requires the development profile, disabled Wi-Fi NVS, legacy Wi-Fi CLI, and P4 preparation"
#endif
#define REAL_SCAN_WORKER_STACK_BYTES 4096u
static const char *TAG="adr091_real_scan";
static QueueHandle_t s_jobs, s_results;
static esp_netif_t *s_sta;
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

#if CONFIG_UN_GATEWAY_DEV_WIFI_STATION_FIXTURE
#if CONFIG_ESP_WIFI_ENABLE_ROAMING_APP
#error "Station fixture must not enable SDK roaming/reconnect"
#endif
#define STATION_MAILBOX_READY UINT32_C(0x534c4142)
volatile station_lab_mailbox_t g_station_lab_mailbox;
static station_fixture_policy_t s_station_policy;
static portMUX_TYPE s_station_events_gate=portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_link_losses, s_ip_losses;
static void station_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)data;
    portENTER_CRITICAL(&s_station_events_gate);
    if (base==WIFI_EVENT && id==WIFI_EVENT_STA_DISCONNECTED) ++s_link_losses;
    if (base==IP_EVENT && id==IP_EVENT_STA_LOST_IP) ++s_ip_losses;
    portEXIT_CRITICAL(&s_station_events_gate);
}
static void wipe_volatile(volatile void *ptr, size_t n)
{
    volatile uint8_t *p=ptr; while(n--) *p++=0;
}
static uint64_t station_ms(void) { return (uint64_t)esp_timer_get_time()/1000u; }
static bool all_zero(const uint8_t *p, size_t n)
{
    uint8_t aggregate=0; while(n--) aggregate |= *p++; return aggregate==0;
}
typedef struct { bool netif_up, link_up, dhcp_bound, ipv4_nonzero, usable; } station_netif_snapshot_t;
static esp_err_t station_netif_snapshot(void *arg)
{
    station_netif_snapshot_t *out=arg;
    struct netif *netif=esp_netif_get_netif_impl(s_sta);
    if (!netif) return ESP_FAIL;
    const ip4_addr_t *ip=netif_ip4_addr(netif);
    out->netif_up=netif_is_up(netif); out->link_up=netif_is_link_up(netif);
    out->dhcp_bound=dhcp_supplied_address(netif)!=0;
    out->ipv4_nonzero=!ip4_addr_isany_val(*ip);
    out->usable=out->ipv4_nonzero && !ip4_addr_isany_val(*netif_ip4_netmask(netif)) &&
        !ip4_addr_isloopback(ip) &&
        !ip4_addr_islinklocal(ip) && !ip4_addr_ismulticast(ip) &&
        !ip4_addr_isbroadcast_u32(ip4_addr_get_u32(ip), netif);
    return ESP_OK;
}
static bool station_lab_run(void)
{
    /* Single radio worker owns these bounded buffers; keep large SDK
     * configuration objects off its existing 4 KiB stack. */
    static station_lab_mailbox_t lab;
    static wifi_config_t config, prior;
    wifi_ap_record_t ap={0}; esp_netif_ip_info_t ip={0}; esp_netif_dhcp_status_t dhcp;
    station_netif_snapshot_t baseline={0};
    bool connected=false, cleanup_ok=true, configured=false;
    uint8_t expected_ssid[32]={0}, expected_len=0, expected_auth=0;
    uint64_t connected_at=0; uint32_t connected_link_events=0, connected_ip_events=0;
    const uint64_t start=station_ms();
    volatile uint8_t *src=(volatile uint8_t *)&g_station_lab_mailbox;
    uint8_t *dst=(uint8_t *)&lab;
    for(size_t i=0;i<sizeof(lab);i++) dst[i]=src[i];
    wipe_volatile(&g_station_lab_mailbox,sizeof(g_station_lab_mailbox));
    if (!station_fixture_begin(&s_station_policy,start)) goto cleanup;
    ESP_LOGI(TAG,"LAB_STATION attempt=1 phase=baseline");
    if(lab.ready!=STATION_MAILBOX_READY || lab.ssid_len==0 || lab.ssid_len>32 ||
       lab.password_len<8 || lab.password_len>63 || (lab.auth_mode!=1 && lab.auth_mode!=2)) goto cleanup;
#if !CONFIG_ESP_WIFI_ENABLE_WPA3_SAE
    if(lab.auth_mode==2) goto cleanup;
#endif
    for(size_t i=0;i<lab.ssid_len;i++) if(!lab.ssid[i]) goto cleanup;
    for(size_t i=0;i<lab.password_len;i++) if(lab.password[i]<0x20 || lab.password[i]>0x7e) goto cleanup;
    if(esp_wifi_get_config(WIFI_IF_STA,&prior)!=ESP_OK ||
       !all_zero(prior.sta.ssid,sizeof(prior.sta.ssid)) ||
       !all_zero(prior.sta.password,sizeof(prior.sta.password)) ||
       esp_wifi_sta_get_ap_info(&ap)!=ESP_ERR_WIFI_NOT_CONNECT ||
       esp_netif_get_ip_info(s_sta,&ip)!=ESP_OK || ip.ip.addr!=0 ||
       esp_netif_is_netif_up(s_sta) ||
       esp_netif_dhcpc_get_status(s_sta,&dhcp)!=ESP_OK || dhcp==ESP_NETIF_DHCP_STARTED ||
       esp_netif_tcpip_exec(station_netif_snapshot,&baseline)!=ESP_OK ||
       baseline.netif_up || baseline.link_up || baseline.dhcp_bound || baseline.ipv4_nonzero) {
        ESP_LOGE(TAG,"LAB_STATION baseline=not_fresh"); goto cleanup;
    }
    expected_len=lab.ssid_len; expected_auth=lab.auth_mode;
    memcpy(expected_ssid,lab.ssid,expected_len);
    memcpy(config.sta.ssid,lab.ssid,lab.ssid_len);
    memcpy(config.sta.password,lab.password,lab.password_len);
    config.sta.threshold.authmode=lab.auth_mode==1 ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_WPA3_PSK;
    config.sta.pmf_cfg.capable=true; config.sta.pmf_cfg.required=lab.auth_mode==2;
    config.sta.failure_retry_cnt=0;
    wipe_volatile(&lab,sizeof(lab));
    configured=true; /* cleanup even if the SDK call partially changes state */
    if(esp_wifi_set_config(WIFI_IF_STA,&config)!=ESP_OK) {
        ESP_LOGE(TAG,"LAB_STATION config_submission=failed"); goto cleanup;
    }
    if(esp_wifi_connect()!=ESP_OK) { ESP_LOGE(TAG,"LAB_STATION connect_submission=failed"); goto cleanup; }
    wipe_volatile(&config,sizeof(config));
    while(!station_fixture_timed_out(&s_station_policy,station_ms())) {
        const esp_err_t ar=esp_wifi_sta_get_ap_info(&ap);
        const bool associated=ar==ESP_OK && memcmp(ap.ssid,expected_ssid,expected_len)==0 &&
            (expected_len==32 || ap.ssid[expected_len]==0) &&
            ((expected_auth==1 && (ap.authmode==WIFI_AUTH_WPA2_PSK || ap.authmode==WIFI_AUTH_WPA2_WPA3_PSK)) ||
             (expected_auth==2 && (ap.authmode==WIFI_AUTH_WPA3_PSK || ap.authmode==WIFI_AUTH_WPA2_WPA3_PSK)));
        station_netif_snapshot_t snapshot={0};
        bool live=esp_netif_tcpip_exec(station_netif_snapshot,&snapshot)==ESP_OK;
        bool dhcp_started=esp_netif_dhcpc_get_status(s_sta,&dhcp)==ESP_OK && dhcp==ESP_NETIF_DHCP_STARTED;
        uint32_t links, ips;
        portENTER_CRITICAL(&s_station_events_gate); links=s_link_losses; ips=s_ip_losses; portEXIT_CRITICAL(&s_station_events_gate);
        ESP_LOGI(TAG,"LAB_STATION elapsed_ms=%llu associated=%u dhcp_started=%u dhcp_bound=%u netif_up=%u link_up=%u usable_ipv4=%u link_events=%lu ip_loss_events=%lu",
                 (unsigned long long)(station_ms()-start),associated,dhcp_started,snapshot.dhcp_bound,
                 snapshot.netif_up,snapshot.link_up,snapshot.usable,(unsigned long)links,(unsigned long)ips);
        BLE_STACK_DIAG("lab_station_observe","wifi_scan");
        const bool observed=station_fixture_observe(&s_station_policy,station_ms(),associated,
            dhcp_started && live && snapshot.dhcp_bound, snapshot.netif_up && snapshot.link_up, snapshot.usable);
        if(observed && !connected) {
            connected=true; connected_at=station_ms();
            connected_link_events=links; connected_ip_events=ips;
        }
        if(connected && (!observed || links!=connected_link_events || ips!=connected_ip_events ||
                         station_ms()-connected_at>=5000u)) break;
        vTaskDelay(pdMS_TO_TICKS(250));
    }
    ESP_LOGI(TAG,"LAB_STATION observed_once=%u elapsed_ms=%llu observed_duration_ms=%llu",
             connected,(unsigned long long)(station_ms()-start),
             (unsigned long long)(connected ? station_ms()-connected_at : 0u));
cleanup:
    wipe_volatile(&lab,sizeof(lab)); wipe_volatile(&prior,sizeof(prior)); wipe_volatile(&config,sizeof(config));
    if(configured) {
        esp_err_t err=esp_wifi_disconnect();
        if(err!=ESP_OK && err!=ESP_ERR_WIFI_NOT_CONNECT) cleanup_ok=false;
        const uint64_t cleanup_start=station_ms();
        while(station_ms()-cleanup_start<5000u && esp_wifi_sta_get_ap_info(&ap)==ESP_OK)
            vTaskDelay(pdMS_TO_TICKS(100));
        if(esp_wifi_sta_get_ap_info(&ap)!=ESP_ERR_WIFI_NOT_CONNECT) cleanup_ok=false;
        err=esp_netif_dhcpc_stop(s_sta);
        if(err!=ESP_OK && err!=ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) cleanup_ok=false;
        memset(&ip,0,sizeof(ip));
        if(esp_netif_set_ip_info(s_sta,&ip)!=ESP_OK) cleanup_ok=false;
        memset(&config,0,sizeof(config));
        if(esp_wifi_set_config(WIFI_IF_STA,&config)!=ESP_OK) cleanup_ok=false;
    }
    wipe_volatile(&config,sizeof(config));
    station_fixture_finish(&s_station_policy,cleanup_ok);
    uint32_t final_link_events, final_ip_events;
    portENTER_CRITICAL(&s_station_events_gate);
    final_link_events=s_link_losses; final_ip_events=s_ip_losses;
    portEXIT_CRITICAL(&s_station_events_gate);
    ESP_LOGI(TAG,"LAB_STATION cleanup=%s retry_per_boot=disabled link_events=%lu ip_loss_events=%lu",
             cleanup_ok?"complete":"restart_required",
             (unsigned long)final_link_events,(unsigned long)final_ip_events);
    BLE_STACK_DIAG("lab_station_cleanup","wifi_scan");
    return cleanup_ok;
}
#endif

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
static void scan_worker(void *unused)
{
    (void)unused;
    BLE_STACK_DIAG("scan_worker_start","wifi_scan");
    for (;;) {
        real_scan_result_t out={0};
#if CONFIG_UN_GATEWAY_DEV_WIFI_STATION_FIXTURE
        if(g_station_lab_mailbox.ready==STATION_MAILBOX_READY) {
            if(!station_lab_run()) { ESP_LOGE(TAG,"LAB_STATION worker stopped"); vTaskDelete(NULL); return; }
        }
        if(xQueueReceive(s_jobs,&out.token,pdMS_TO_TICKS(100))!=pdTRUE) continue;
#else
        if(xQueueReceive(s_jobs,&out.token,portMAX_DELAY)!=pdTRUE) continue;
#endif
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
#if CONFIG_UN_GATEWAY_DEV_WIFI_STATION_FIXTURE
    if (esp_event_handler_register(WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,station_event,NULL)!=ESP_OK ||
        esp_event_handler_register(IP_EVENT,IP_EVENT_STA_LOST_IP,station_event,NULL)!=ESP_OK) return false;
#endif
    s_jobs=xQueueCreate(1u,sizeof(real_scan_token_t));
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
    return ready() && token.epoch && token.serial && xQueueSend(s_jobs,&token,0)==pdTRUE;
}
bool real_scan_receive(real_scan_result_t *out)
{
    return ready() && out && xQueueReceive(s_results,out,0)==pdTRUE;
}
