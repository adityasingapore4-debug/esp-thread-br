#include "wifi_reset_driver.h"
#include <stddef.h>

bool wifi_reset_driver_cleanup(const wifi_reset_driver_ops_t *ops, bool active)
{
    if (!ops || !ops->init || !ops->stop || !ops->flash_storage ||
        !ops->restore || !ops->deinit || !ops->read_sta) return false;
    if (active ? !ops->stop(ops->ctx) : !ops->init(ops->ctx)) return false;
    if (!ops->flash_storage(ops->ctx) || !ops->restore(ops->ctx) ||
        !ops->deinit(ops->ctx)) return false;
    if (!ops->init(ops->ctx)) return false;
    uint8_t ssid[32]={0}, password[64]={0};
    bool ok=ops->read_sta(ops->ctx,ssid,password);
    for (size_t i=0;i<sizeof(ssid);++i) if (ssid[i]) ok=false;
    for (size_t i=0;i<sizeof(password);++i) if (password[i]) ok=false;
    volatile uint8_t *p=ssid;
    for (size_t i=0;i<sizeof(ssid);++i) p[i]=0;
    p=password;
    for (size_t i=0;i<sizeof(password);++i) p[i]=0;
    if (!ops->deinit(ops->ctx)) ok=false;
    return ok;
}
