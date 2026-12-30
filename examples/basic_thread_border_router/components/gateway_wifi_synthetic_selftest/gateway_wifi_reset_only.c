#include "gateway_wifi_reset_only.h"

#include "sdkconfig.h"
#include "wifi_store_nvs.h"
#if CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN
#include "wifi_real_scan.h"
#endif
#if !CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN
extern bool gateway_wifi_reset_idle_driver(void);
#endif

bool gateway_wifi_reset_only_early(void)
{
    /* There is no normal Wi-Fi owner or radio worker on this boot. The real
     * scan profile still enters its DP2-A radio fence before SDK cleanup. */
#if CONFIG_UN_GATEWAY_DEV_WIFI_REAL_SCAN
    if (real_radio_reset_begin() != REAL_RESET_ABSENT ||
        !real_radio_reset_driver()) return false;
#else
    if (!gateway_wifi_reset_idle_driver()) return false;
#endif
    wifi_nvs_adapter_t adapter;
    (void)wifi_nvs_boundary(&adapter);
    const bool ok = wifi_nvs_reset_cleanup(&adapter) &&
                    wifi_nvs_reset_legacy_cli_cleanup(&adapter);
    wifi_nvs_close(&adapter);
    return ok;
}
