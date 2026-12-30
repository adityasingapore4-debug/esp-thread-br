#include "esp_wifi.h"
#include "wifi_reset_driver.h"
#include <string.h>

static bool driver_init(void *unused)
{
    (void)unused;
    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    return esp_wifi_init(&config) == ESP_OK;
}
static bool driver_stop(void *unused)
{ (void)unused; return esp_wifi_stop() == ESP_OK; }
static bool driver_flash(void *unused)
{ (void)unused; return esp_wifi_set_storage(WIFI_STORAGE_FLASH) == ESP_OK; }
static bool driver_restore(void *unused)
{ (void)unused; return esp_wifi_restore() == ESP_OK; }
static bool driver_deinit(void *unused)
{ (void)unused; return esp_wifi_deinit() == ESP_OK; }
static bool driver_read(void *unused, uint8_t ssid[32], uint8_t password[64])
{
    (void)unused;
    wifi_config_t config = {0};
    bool ok = esp_wifi_get_config(WIFI_IF_STA, &config) == ESP_OK;
    if (ok) {
        memcpy(ssid, config.sta.ssid, 32u);
        memcpy(password, config.sta.password, 64u);
    }
    volatile uint8_t *bytes = (volatile uint8_t *)&config;
    for (size_t i = 0; i < sizeof(config); ++i) bytes[i] = 0;
    return ok;
}

bool gateway_wifi_reset_idle_driver(void)
{
    const wifi_reset_driver_ops_t ops = {
        NULL, driver_init, driver_stop, driver_flash,
        driver_restore, driver_deinit, driver_read
    };
    return wifi_reset_driver_cleanup(&ops, false);
}
