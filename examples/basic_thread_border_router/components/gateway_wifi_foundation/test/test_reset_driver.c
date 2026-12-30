#include "wifi_reset_driver.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    char calls[16];
    unsigned count, fail_at;
    bool persisted, restore_effective;
} fixture_t;
static bool call(fixture_t *f,char name)
{
    f->calls[f->count++]=name;
    return f->count!=f->fail_at;
}
static bool init(void *p) { return call(p,'I'); }
static bool stop(void *p) { return call(p,'S'); }
static bool flash(void *p) { return call(p,'F'); }
static bool restore(void *p)
{
    fixture_t *f=p;
    if (!call(f,'R')) return false;
    if (f->restore_effective) f->persisted=false;
    return true;
}
static bool deinit(void *p) { return call(p,'D'); }
static bool read_sta(void *p,uint8_t ssid[32],uint8_t password[64])
{
    fixture_t *f=p;
    if (!call(f,'V')) return false;
    if(f->persisted) { ssid[0]='X'; password[0]='Y'; }
    return true;
}
static void run(bool active,unsigned fail_at,bool effective,bool success)
{
    fixture_t f={.fail_at=fail_at,.persisted=true,.restore_effective=effective};
    wifi_reset_driver_ops_t ops={&f,init,stop,flash,restore,deinit,read_sta};
    assert(wifi_reset_driver_cleanup(&ops,active)==success);
    assert(f.calls[0]==(active?'S':'I'));
    if(success) {
        assert(f.count==7 && !memcmp(f.calls+1,"FRDIVD",6));
        assert(!f.persisted);
    }
}
int main(void)
{
    run(true,0,true,true);
    run(false,0,true,true);
    run(true,0,false,false); /* restore OK with stale flash readback */
    for(unsigned i=1;i<=7;i++) run(true,i,true,false);
    puts("PASS driver restore and fresh-init verification");
    return 0;
}
