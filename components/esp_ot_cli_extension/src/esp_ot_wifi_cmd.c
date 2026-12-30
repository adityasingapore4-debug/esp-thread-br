/*
 * SPDX-FileCopyrightText: 2021-2022 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "esp_ot_wifi_cmd.h"

#include <string.h>

#include "sdkconfig.h"
#include "esp_event.h"
#include "esp_mac.h"
#include "esp_ot_cli_extension.h"
#include "openthread/cli.h"

/* esp_ot_ip.c still posts these events. Wi-Fi connection and credentials are
 * admitted only by the Gateway owner, never by the unauthenticated OT CLI. */
ESP_EVENT_DEFINE_BASE(WIFI_ADDRESS_EVENT);

void esp_ot_wifi_border_router_init_flag_set(bool initialized)
{
    (void)initialized;
}

esp_err_t esp_ot_wifi_connect(const char *ssid, const char *password)
{
    (void)ssid;
    (void)password;
    return ESP_ERR_NOT_SUPPORTED;
}

#if CONFIG_UN_GATEWAY_DEV_P4_TLS_SMOKE
esp_err_t esp_ot_wifi_connect_dev_readonly(const char *ssid, const char *password)
{
    (void)ssid;
    (void)password;
    return ESP_ERR_NOT_SUPPORTED;
}
#endif

esp_err_t esp_ot_wifi_disconnect(void)
{
    return ESP_ERR_NOT_SUPPORTED;
}

otError esp_ot_process_wifi_cmd(void *context, uint8_t count, char *args[])
{
    (void)context;
    if (count == 0) {
        otCliOutputFormat("wifi state | wifi mac sta | wifi mac ap\n");
        otCliOutputFormat("Wi-Fi credentials and connection are Gateway-owner controlled\n");
        return OT_ERROR_NONE;
    }
    if (strcmp(args[0], "state") == 0 && count == 1) {
        otCliOutputFormat("Gateway-owner controlled\n");
        return OT_ERROR_NONE;
    }
    if (strcmp(args[0], "mac") == 0 && count == 2) {
        uint8_t mac[6];
        esp_mac_type_t type;
        if (strcmp(args[1], "sta") == 0) type = ESP_MAC_WIFI_STA;
        else if (strcmp(args[1], "ap") == 0) type = ESP_MAC_WIFI_SOFTAP;
        else return OT_ERROR_INVALID_ARGS;
        if (esp_read_mac(mac, type) != ESP_OK) return OT_ERROR_FAILED;
        otCliOutputFormat("%02x:%02x:%02x:%02x:%02x:%02x\n",
                          mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        return OT_ERROR_NONE;
    }
    /* Reject connect, disconnect, config and config clear. In particular,
     * neither CLI arguments nor the historical NVS password are printed. */
    return OT_ERROR_NOT_IMPLEMENTED;
}

/* Retained ABI entry points fail closed for legacy callers. The only cleanup
 * of historical wifi_config keys occurs in the owner-local reset operation. */
esp_err_t esp_ot_wifi_config_init(void) { return ESP_OK; }
esp_err_t esp_ot_wifi_config_set_ssid(const char *ssid)
{
    (void)ssid;
    return ESP_ERR_NOT_SUPPORTED;
}
esp_err_t esp_ot_wifi_config_get_ssid(char *ssid)
{
    if (ssid) ssid[0] = '\0';
    return ESP_ERR_NOT_SUPPORTED;
}
esp_err_t esp_ot_wifi_config_set_password(const char *password)
{
    (void)password;
    return ESP_ERR_NOT_SUPPORTED;
}
esp_err_t esp_ot_wifi_config_get_password(char *password)
{
    if (password) password[0] = '\0';
    return ESP_ERR_NOT_SUPPORTED;
}
esp_err_t esp_ot_wifi_config_clear(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_ot_wifi_state_t esp_ot_wifi_state_get(void) { return OT_WIFI_DISCONNECTED; }
