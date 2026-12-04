#!/usr/bin/env python3
"""Exercise the actual station security observation helpers; not SDK event provenance."""
import pathlib
import subprocess
import tempfile

src = (pathlib.Path(__file__).resolve().parent.parent / "wifi_real_scan.c").read_text()
start = src.index("typedef struct {\n    bool open, seen, invalid, required;")
end = src.index("static station_security_evidence_t s_security;", start)
prefix = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef enum { WIFI_AUTH_WPA2_PSK=3, WIFI_AUTH_WPA3_PSK=6,
               WIFI_AUTH_WPA2_WPA3_PSK=7 } wifi_auth_mode_t;
typedef struct {
    uint8_t ssid[32], ssid_len, bssid[6], channel;
    wifi_auth_mode_t authmode;
    uint16_t aid;
} wifi_event_sta_connected_t;
typedef struct {
    uint8_t bssid[6], ssid[33];
    wifi_auth_mode_t authmode;
} wifi_ap_record_t;
'''
cases = r'''
int main(void) {
    station_security_evidence_t e={0};
    wifi_event_sta_connected_t ev={.ssid={'a'},.ssid_len=1,.bssid={1},.aid=4,.authmode=WIFI_AUTH_WPA3_PSK};
    wifi_ap_record_t ap={.bssid={1},.authmode=WIFI_AUTH_WPA2_WPA3_PSK};
    uint8_t ssid[]={'a'};
#define SAMPLE(seen,matching,aid_ok,aid,mode) security_evidence_sample(&e,seen,matching,&ap,aid_ok,aid,ssid,1,mode)
    security_evidence_connected(&e,&ev);
    assert(!e.seen);
    security_evidence_begin(&e);
    assert(SAMPLE(false,true,true,4,2)==SECURITY_PENDING);
    security_evidence_connected(&e,&ev);
    assert(SAMPLE(false,true,true,4,2)==SECURITY_PENDING);
    assert(SAMPLE(true,true,true,4,2)==SECURITY_MATCH);
    assert(e.live_aid==4);
    assert(SAMPLE(true,true,true,4,2)==SECURITY_MATCH);
    assert(SAMPLE(true,true,true,4,1)==SECURITY_REJECT);
    assert(SAMPLE(true,false,true,4,2)==SECURITY_REJECT);
    assert(SAMPLE(true,true,false,4,2)==SECURITY_REJECT);
    assert(SAMPLE(true,true,true,5,2)==SECURITY_REJECT);
    assert(SAMPLE(true,true,true,0,2)==SECURITY_REJECT);
    assert(e.live_aid==4);
    ap.bssid[0]=2; assert(SAMPLE(true,true,true,4,2)==SECURITY_REJECT); ap.bssid[0]=1;
    ssid[0]='b'; assert(SAMPLE(true,true,true,4,2)==SECURITY_REJECT); ssid[0]='a';
    ap.authmode=WIFI_AUTH_WPA3_PSK; assert(SAMPLE(true,true,true,4,2)==SECURITY_REJECT);
    ap.authmode=WIFI_AUTH_WPA2_WPA3_PSK;
    security_evidence_connected(&e,&ev); assert(SAMPLE(true,true,true,4,2)==SECURITY_REJECT);
    security_evidence_begin(&e); security_evidence_disconnect(&e);
    security_evidence_connected(&e,&ev); assert(SAMPLE(true,true,true,4,2)==SECURITY_REJECT);
    security_evidence_begin(&e); security_evidence_connected(&e,&ev);
    security_evidence_disconnect(&e); assert(SAMPLE(true,true,true,4,2)==SECURITY_REJECT);
    security_evidence_close(&e); security_evidence_connected(&e,&ev); assert(!e.seen);
    security_evidence_begin(&e); assert(SAMPLE(false,true,true,4,2)==SECURITY_PENDING);
    assert(e.live_aid==0);
    /* Event AID unavailable or mismatched is not authority. First live
       observation still requires all other event and AP matches. */
    ev.aid=0; security_evidence_connected(&e,&ev);
    assert(e.seen && !e.invalid && e.live_aid==0);
    assert(SAMPLE(false,true,true,7,2)==SECURITY_PENDING && e.live_aid==0);
    assert(SAMPLE(true,true,false,7,2)==SECURITY_REJECT && e.live_aid==0);
    assert(SAMPLE(true,true,true,0,2)==SECURITY_REJECT && e.live_aid==0);
    assert(SAMPLE(true,true,true,7,2)==SECURITY_MATCH && e.live_aid==7);
    assert(SAMPLE(true,true,true,8,2)==SECURITY_REJECT && e.live_aid==7);
    assert(SAMPLE(true,true,true,7,2)==SECURITY_MATCH);
    security_evidence_disconnect(&e);
    assert(SAMPLE(true,true,true,7,2)==SECURITY_REJECT);
    security_evidence_close(&e); assert(e.live_aid==0);
    security_evidence_begin(&e); ev.aid=99; security_evidence_connected(&e,&ev);
    assert(SAMPLE(true,true,true,8,2)==SECURITY_MATCH && e.live_aid==8);
    security_evidence_begin(&e);
    ev.authmode=WIFI_AUTH_WPA2_PSK; security_evidence_connected(&e,&ev);
    assert(SAMPLE(true,true,true,4,2)==SECURITY_REJECT);
    security_evidence_begin(&e); security_evidence_connected(&e,NULL);
    assert(SAMPLE(true,true,true,4,2)==SECURITY_REJECT);
    security_evidence_begin(&e); ev.ssid_len=33; security_evidence_connected(&e,&ev);
    assert(SAMPLE(true,true,true,4,2)==SECURITY_REJECT);
    puts("station security evidence helper tests passed");
    return 0;
}
'''
with tempfile.TemporaryDirectory(prefix="adr091-security-evidence-") as tmp:
    path = pathlib.Path(tmp)/"test.c"
    exe = pathlib.Path(tmp)/"test"
    path.write_text(prefix + src[start:end] + cases)
    subprocess.run(["cc","-std=c11","-Wall","-Wextra","-Werror",str(path),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
