#include "gateway_reset_boot.h"
#include "provisioning_v2.h"
#include "system_reset.h"
#include "esp_log.h"
#include <stddef.h>

bool gateway_reset_boot_allows_normal(bool (*wifi_cleanup)(void),
                                      bool (*thread_cleanup)(void))
{
    const int status = provisioning_v2_reset_boot_status();
    if (status == 0) return true;
    if (status != 1 || wifi_cleanup == NULL || thread_cleanup == NULL) {
        ESP_LOGE("gateway_reset", "Reset decision invalid or unavailable; blocking startup");
    } else {
        (void)system_reset_resume_pending_with_owners(wifi_cleanup, thread_cleanup);
    }
    return false;
}
