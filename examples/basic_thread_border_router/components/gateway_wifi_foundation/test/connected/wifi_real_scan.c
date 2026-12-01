#include "wifi_real_scan.h"
#include "ble_stack_diagnostics.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_log.h"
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
        if(xQueueReceive(s_jobs,&out.token,portMAX_DELAY)!=pdTRUE) continue;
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
