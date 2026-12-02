#!/usr/bin/env python3
"""Test actual radio evidence helpers with a deterministic host lock/clock.
Not an SDK, RTOS, or physical radio test.
"""
import pathlib
import subprocess
import tempfile

root = pathlib.Path(__file__).resolve().parent
src = (root.parent / "wifi_real_scan.c").read_text()
header = (root.parent / "wifi_real_scan.h").read_text()
start = src.index("static bool evidence_identity(")
end = src.index("bool real_station_status(", start)
same = src[src.index("static bool same_station("):src.index("static void wipe(")]
prefix = r'''
#include <assert.h>
#include <string.h>
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
static int locked;
static uint64_t clock_us;
static int s_station_gate;
#define portENTER_CRITICAL(p) do { (void)(p); assert(!locked); locked=1; } while(0)
#define portEXIT_CRITICAL(p) do { (void)(p); assert(locked); locked=0; } while(0)
static int64_t esp_timer_get_time(void) { assert(!locked); return (int64_t)clock_us; }
#define OBSERVATION_MAX_GAP_US 750000u
#define OBSERVATION_WINDOW_US 5000000u
'''
state = r'''
static bool s_station_busy,s_station_stop,s_radio_fenced,s_observer_armed,s_observer_invalid;
static uint64_t s_observed_since_us,s_sample_start_us,s_sample_end_us,s_final_request_us;
static bool s_validation_published;
static real_station_status_t s_station_status;
'''
tests = r'''
static real_station_token_t token={.epoch=1,.ticket=2,.prior_generation=3,.id={4}};
static int published,admitted;
static bool reserve(void *arg){(void)arg;assert(locked);published++;return true;}
static bool cas(void *arg){(void)arg;assert(locked);admitted++;return true;}
static bool lost_cas(void *arg){(void)arg;assert(locked);return false;}
static void reset(void) {
    s_station_busy=true;s_station_stop=false;s_radio_fenced=false;
    s_observer_armed=true;s_observer_invalid=false;s_validation_published=false;
    s_observed_since_us=1000000;s_sample_start_us=6000000;s_sample_end_us=6010000;
    s_final_request_us=0;clock_us=6020000;published=admitted=0;
    s_station_status=(real_station_status_t){.token=token,.associated=true,.ip_ready=true};
}
static void final_sample(void) {
    s_sample_start_us=clock_us+10000;s_sample_end_us=clock_us+20000;clock_us+=30000;
}
int main(void) {
    reset();assert(real_station_publish_validation(token,1000,0,reserve,NULL));
    assert(real_station_guard_promotion(token,cas,NULL)==REAL_PROMOTION_WAIT);
    assert(!admitted);final_sample();
    assert(real_station_guard_promotion(token,cas,NULL)==REAL_PROMOTION_ADMITTED);
    assert(admitted==1);s_observer_invalid=true;assert(admitted==1);
    reset();s_observer_invalid=true;
    assert(!real_station_publish_validation(token,1000,0,reserve,NULL)&&!published);
    reset();assert(real_station_publish_validation(token,1000,0,reserve,NULL));
    assert(real_station_guard_promotion(token,cas,NULL)==REAL_PROMOTION_WAIT);
    final_sample();s_observer_invalid=true;
    assert(real_station_guard_promotion(token,cas,NULL)==REAL_PROMOTION_INVALID&&!admitted);
    reset();assert(!real_station_publish_validation(token,1001,0,reserve,NULL));
    reset();clock_us=45000000;
    s_observed_since_us=39000000;s_sample_start_us=44980000;s_sample_end_us=44990000;
    assert(!real_station_publish_validation(token,39000,0,reserve,NULL));
    reset();real_station_token_t wrong=token;wrong.ticket++;
    assert(!real_station_publish_validation(wrong,1000,0,reserve,NULL));
    reset();assert(real_station_publish_validation(token,1000,0,reserve,NULL));
    assert(real_station_guard_promotion(wrong,cas,NULL)==REAL_PROMOTION_INVALID);
    assert(real_station_guard_promotion(token,cas,NULL)==REAL_PROMOTION_WAIT);
    final_sample();assert(real_station_guard_promotion(token,lost_cas,NULL)==REAL_PROMOTION_CONTENDED);
    reset();assert(real_station_publish_validation(token,1000,0,reserve,NULL));
    assert(real_station_guard_promotion(token,cas,NULL)==REAL_PROMOTION_WAIT);
    clock_us+=800000;
    assert(real_station_guard_promotion(token,cas,NULL)==REAL_PROMOTION_INVALID&&!admitted);
    puts("radio evidence guard deterministic tests passed");return 0;
}
'''
with tempfile.TemporaryDirectory(prefix="adr091-evidence-") as tmp:
    path=pathlib.Path(tmp)/"test.c"
    exe=pathlib.Path(tmp)/"test"
    path.write_text(prefix+header.replace("#pragma once","")+state+same+src[start:end]+tests)
    subprocess.run(["cc","-std=c11","-Wall","-Wextra","-Werror",str(path),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
