#!/usr/bin/env python3
"""Compile the actual radio lifecycle, admission and reset-worker functions with deterministic SDK/RTOS stubs."""
import pathlib
import subprocess
import tempfile

src = (pathlib.Path(__file__).resolve().parents[1] / "wifi_real_scan.c").read_text()
parts = [
    src[src.index("static bool reset_worker_step(void)"):src.index("static void scan_worker(void *unused)")],
    src[src.index("bool real_scan_start(void)"):src.index("bool real_radio_reset_quiescent(void)")],
    src[src.index("bool real_scan_submit(real_scan_token_t token)"):src.index("void real_station_stop_committed(void)")],
]
prefix = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef int portMUX_TYPE;
#define portENTER_CRITICAL(p) ((void)(p))
#define portEXIT_CRITICAL(p) ((void)(p))
#define pdTRUE 1
#define pdPASS 1
#define ESP_OK 0
#define WIFI_STORAGE_RAM 1
#define WIFI_MODE_STA 1
#define WIFI_INIT_CONFIG_DEFAULT() 0
#define REAL_SCAN_WORKER_STACK_BYTES 4096u
#define BLE_STACK_DIAG(a,b) ((void)0)
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGI(...) ((void)0)
#define UN_ADR091_WIFI_SECURITY_DIAGNOSTICS_DISABLED 1
typedef int wifi_init_config_t, esp_err_t;
typedef struct { uint64_t epoch,serial; } real_scan_token_t;
typedef struct { real_scan_token_t scan; bool station; } radio_job_t;
typedef struct { int unused; } real_scan_result_t;
typedef struct { uint64_t epoch,ticket; uint32_t prior_generation; uint8_t id[16]; } real_station_token_t;
typedef struct { uint8_t mode,ssid_len,secret_len,ssid[32],secret[63]; } real_station_config_t;
typedef struct { real_station_token_t token; bool maintenance,ip_ready,failed,finished,cleanup_ok; } real_station_status_t;
typedef struct { int phase; } station_worker_t;
enum { STATION_IDLE, STATION_OBSERVE, STATION_DISCONNECT };
typedef enum { RADIO_NOT_STARTED, RADIO_STARTING, RADIO_ACTIVE, RADIO_FAILED } radio_life_t;
typedef enum { REAL_RESET_WAIT, REAL_RESET_ACTIVE, REAL_RESET_ABSENT, REAL_RESET_FAILED } real_reset_start_t;
static int s_station_gate,s_ready_gate;
static radio_life_t s_radio_life;
static bool s_reset_requested,s_reset_quiescent,s_reset_failed,s_radio_fenced,s_station_stop,s_station_busy,s_observer_armed,s_observer_invalid,s_validation_published,s_started;
static unsigned s_submit_inflight;
static uint32_t s_submit_serial;
static uint64_t s_observed_since_us,s_sample_start_us,s_sample_end_us,s_final_request_us;
static real_station_config_t s_station_config;
static real_station_status_t s_station_status;
static station_worker_t s_worker;
static void *s_sta,*s_jobs,*s_results;
static const char *TAG="test";
static bool mock_ready,mock_init_fail,mock_queue_pause,mock_reset_during_init,mock_queue_fail,mock_cleanup_fail;
static unsigned queued,radio_calls,scan_drops,station_drops;
static void wipe(void *p,size_t n){memset(p,0,n);}
static bool ready(void){return mock_ready;}
static bool reset_worker_step(void);
static real_reset_start_t real_radio_reset_begin(void);
static void scan_worker(void *p){(void)p;}
static void station_cleanup(void){s_worker.phase=STATION_IDLE;s_station_status.finished=true;s_station_status.cleanup_ok=!mock_cleanup_fail;}
static void station_step(void){s_worker.phase=STATION_IDLE;s_station_status.finished=true;s_station_status.cleanup_ok=!mock_cleanup_fail;}
static void *esp_netif_create_default_wifi_sta(void){radio_calls++;return &s_sta;}
static int esp_wifi_init(const wifi_init_config_t *p)
{(void)p;radio_calls++;if(mock_reset_during_init){mock_reset_during_init=false;assert(real_radio_reset_begin()==REAL_RESET_WAIT);}return mock_init_fail?-1:ESP_OK;}
static int esp_wifi_set_storage(int x){(void)x;radio_calls++;return ESP_OK;}
static int esp_wifi_set_mode(int x){(void)x;radio_calls++;return ESP_OK;}
static int esp_wifi_start(void){radio_calls++;return ESP_OK;}
static const char *esp_err_to_name(int x){(void)x;return "error";}
static void *xQueueCreate(unsigned n,unsigned size){(void)n;(void)size;return mock_queue_fail?NULL:&s_jobs;}
static int xTaskCreate(void (*fn)(void *),const char *name,unsigned stack,void *arg,int prio,void *handle)
{(void)fn;(void)name;(void)stack;(void)arg;(void)prio;(void)handle;return pdPASS;}
static int xQueueSend(void *q,const void *job,unsigned wait)
{
    (void)q;(void)job;(void)wait;
    if(mock_queue_pause){mock_queue_pause=false;assert(real_radio_reset_begin()==REAL_RESET_ACTIVE);assert(reset_worker_step());assert(!s_reset_quiescent);}
    ++queued;return pdTRUE;
}
static int xQueueReceive(void *q,void *out,unsigned wait)
{
    (void)out;(void)wait;
    if(!queued)return 0;
    --queued;
    if(q==s_jobs) ++scan_drops;
    else ++station_drops;
    return pdTRUE;
}
static void reset_fixture(void)
{
    s_radio_life=RADIO_NOT_STARTED;s_reset_requested=s_reset_quiescent=s_reset_failed=false;
    s_radio_fenced=s_station_stop=s_station_busy=s_started=false;s_submit_inflight=s_submit_serial=0;
    s_worker.phase=STATION_IDLE;queued=radio_calls=scan_drops=station_drops=0;mock_ready=false;mock_init_fail=false;mock_queue_pause=mock_reset_during_init=mock_queue_fail=mock_cleanup_fail=false;
}
'''
suffix = r'''
int main(void)
{
    reset_fixture();
    assert(real_radio_reset_begin()==REAL_RESET_ABSENT);
    assert(!real_scan_start() && !radio_calls);

    reset_fixture();mock_init_fail=true;
    assert(!real_scan_start());
    assert(real_radio_reset_begin()==REAL_RESET_FAILED);
    assert(!s_reset_quiescent);

    reset_fixture();mock_queue_fail=true;
    assert(!real_scan_start() && radio_calls>=4);
    assert(real_radio_reset_begin()==REAL_RESET_FAILED && !s_reset_quiescent);

    reset_fixture();mock_reset_during_init=true;
    assert(real_scan_start());
    assert(real_radio_reset_begin()==REAL_RESET_ACTIVE && !s_reset_quiescent);
    assert(reset_worker_step() && s_reset_quiescent);

    reset_fixture();assert(real_scan_start());mock_ready=true;
    real_scan_token_t scan={1,1};mock_queue_pause=true;
    assert(real_scan_submit(scan));assert(!s_reset_quiescent && queued==1);
    assert(reset_worker_step() && s_reset_quiescent && queued==0);
    assert(!real_scan_submit(scan));

    reset_fixture();assert(real_scan_start());mock_ready=true;
    real_station_config_t config={.mode=1,.ssid_len=4,.secret_len=8};
    mock_queue_pause=true;
    assert(real_station_submit_committed(&config));
    assert(!s_reset_quiescent && queued==1);
    assert(reset_worker_step() && s_reset_quiescent && queued==0);
    assert(!real_station_submit_committed(&config));
    reset_fixture();assert(real_scan_start());mock_ready=true;
    s_worker.phase=STATION_OBSERVE;s_station_busy=true;queued=1;
    assert(real_radio_reset_begin()==REAL_RESET_ACTIVE);
    assert(reset_worker_step() && s_reset_quiescent && !s_reset_failed && !queued);
    reset_fixture();assert(real_scan_start());mock_ready=true;
    s_worker.phase=STATION_DISCONNECT;s_station_busy=true;mock_cleanup_fail=true;
    assert(real_radio_reset_begin()==REAL_RESET_ACTIVE);
    assert(reset_worker_step() && s_reset_quiescent && s_reset_failed);
    puts("radio lifecycle and queue interleavings passed");
}
'''
with tempfile.TemporaryDirectory(prefix="dp2a-radio-reset-") as directory:
    path = pathlib.Path(directory) / "test.c"
    binary = pathlib.Path(directory) / "test"
    path.write_text(prefix + "\n".join(parts) + suffix)
    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                    "-Wno-unused-variable", str(path), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
