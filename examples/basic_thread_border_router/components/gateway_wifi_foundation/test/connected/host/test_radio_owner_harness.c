#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
typedef struct { uint64_t epoch,ticket; uint32_t prior_generation; uint8_t id[16]; } wifi_owner_token_t,real_station_token_t;
typedef struct { uint8_t mode,ssid_len,secret_len,ssid[32],secret[63]; } real_station_config_t;
typedef struct { real_station_token_t token; bool associated,ip_ready,failed,finished,cleanup_ok,maintenance; } real_station_status_t;
typedef enum { WIFI_TX_IDLE,WIFI_TX_CONNECTING,WIFI_TX_VALIDATING_IP,WIFI_TX_STABILITY,WIFI_TX_VALIDATED,WIFI_TX_COMMITTED,WIFI_TX_FAILED,WIFI_TX_CANCELLED,WIFI_TX_ROLLBACK,WIFI_TX_COMMITTING } tx_state;
typedef enum { WIFI_EVENT_LINK_LOST,WIFI_EVENT_TIMEOUT,WIFI_EVENT_ASSOCIATED,WIFI_EVENT_IP_READY,WIFI_EVENT_ROLLBACK_SUCCESS,WIFI_EVENT_ROLLBACK_FAILED } wifi_event_t;
enum { WIFI_REC_OUTCOME_UNKNOWN=1,WIFI_REC_RECOVERY_REQUIRED,WIFI_REC_RESTART_REQUIRED };
typedef struct { int state; bool restarting,restart_required; } recovery_t;
typedef struct { bool previous_loaded,boundary_unresolved; uint32_t generation; real_station_config_t previous,candidate; tx_state state; uint64_t started_ms; } tx_t;
typedef struct { int unused; } owner_t;
typedef struct { tx_t tx; owner_t owner; recovery_t recovery; bool radio_dispatched,radio_dispatch_failed,restoring; uint8_t reconnect_failures; uint64_t reconnect_at; wifi_owner_token_t radio_token; } runtime_t;
static bool active,occupied,rollback_ready=true,fail_committed_submit; static uint64_t now; static wifi_owner_token_t tok={.epoch=1,.ticket=2,.prior_generation=3,.id={5}}; static real_station_status_t st; static int candidate_submits,committed_submits,stops,events; static wifi_event_t last_event;
static uint64_t monotonic_ms(void *p){(void)p;return now;}
static bool wifi_owner_active_token(owner_t *o,wifi_owner_token_t *t){(void)o;*t=tok;return active;}
static bool wifi_tx_rollback_ready(tx_t *t){(void)t;return rollback_ready;}
static bool wifi_owner_post_event(owner_t *o,wifi_owner_token_t *t,wifi_event_t e){(void)o;(void)t;events++;last_event=e;return true;}
static void wifi_zero(void *p,size_t n){memset(p,0,n);}
static bool real_station_status(real_station_status_t *p){if(occupied)*p=st;return occupied;}
static bool real_station_submit_committed(const real_station_config_t *p){assert(p->ssid_len); committed_submits++;if(fail_committed_submit)return false;occupied=true;memset(&st,0,sizeof st);st.maintenance=true;return true;}
static bool real_station_submit(real_station_token_t t,const real_station_config_t *p){assert(p->ssid_len);candidate_submits++;occupied=true;memset(&st,0,sizeof st);st.token=t;return true;}
static void real_station_stop_committed(void){stops++;}
static void real_station_stop(real_station_token_t t){(void)t;stops++;}
static bool real_station_release_committed(void){if(!st.cleanup_ok)return false;occupied=false;return true;}
static bool real_station_release(real_station_token_t t){(void)t;if(!st.cleanup_ok)return false;occupied=false;return true;}
static bool real_station_promote(real_station_token_t t){if(!occupied || st.maintenance || st.failed || st.finished || !st.ip_ready || memcmp(&t,&st.token,sizeof t))return false;st.maintenance=true;memset(&st.token,0,sizeof st.token);return true;}

/* IMPLEMENTATION */
static runtime_t fixture(void){runtime_t r={0};r.tx.previous_loaded=true;r.tx.generation=3;r.tx.previous.ssid_len=1;r.tx.candidate.ssid_len=1;return r;}
int main(void){
 runtime_t r=fixture(); real_station_poll(&r); assert(committed_submits==1 && st.maintenance);
 active=true;r.tx.state=WIFI_TX_CONNECTING;real_station_poll(&r);assert(stops==1 && candidate_submits==0);
 st.finished=true;st.cleanup_ok=true;real_station_poll(&r);assert(candidate_submits==0);real_station_poll(&r);assert(candidate_submits==1 && !st.maintenance);
 r.tx.state=WIFI_TX_ROLLBACK;real_station_poll(&r);assert(stops==2);st.finished=true;st.cleanup_ok=true;real_station_poll(&r);assert(committed_submits==2 && r.restoring);
 st.ip_ready=true;real_station_poll(&r);assert(last_event==WIFI_EVENT_ROLLBACK_SUCCESS);
 r.tx.state=WIFI_TX_CANCELLED; int stopped=stops; real_station_poll(&r); assert(stops==stopped);
 active=false;st.ip_ready=false;st.finished=true;st.cleanup_ok=true;now=100;real_station_poll(&r);assert(r.reconnect_at>now);int before=committed_submits;real_station_poll(&r);assert(committed_submits==before);now=r.reconnect_at;real_station_poll(&r);assert(committed_submits==before+1);
 active=true;r.tx.state=WIFI_TX_CONNECTING;st.finished=true;st.cleanup_ok=false;real_station_poll(&r);assert(last_event==WIFI_EVENT_LINK_LOST && candidate_submits==1);
 /* No committed record: failed candidate is cleaned, released, and a fresh
  * transaction in the same carrier can dispatch to the radio. */
 r=fixture(); r.tx.generation=0; r.tx.state=WIFI_TX_ROLLBACK;
 r.radio_dispatched=true; r.radio_token=tok; r.restoring=false;
 occupied=true; memset(&st,0,sizeof(st)); st.token=tok; st.finished=true; st.cleanup_ok=true;
 int prior_events=events; real_station_poll(&r);
 assert(!occupied && events==prior_events+1 && last_event==WIFI_EVENT_ROLLBACK_SUCCESS);
 r.tx.state=WIFI_TX_FAILED; real_station_poll(&r); active=false; real_station_poll(&r);
 active=true; tok.ticket++; tok.id[0]++; r.tx.state=WIFI_TX_CONNECTING;
 int before_candidate=candidate_submits; real_station_poll(&r);
 assert(candidate_submits==before_candidate+1 && occupied && st.token.ticket==tok.ticket);
 /* An unavailable radio submission terminates rollback rather than retrying forever. */
 r=fixture(); r.tx.state=WIFI_TX_ROLLBACK; occupied=false; fail_committed_submit=true;
 prior_events=events; real_station_poll(&r);
 assert(events==prior_events+1 && last_event==WIFI_EVENT_ROLLBACK_FAILED && !r.restoring);
 /* The exact durable candidate transfers without disconnecting. */
 r=fixture(); r.tx.state=WIFI_TX_COMMITTED; occupied=true; memset(&st,0,sizeof st); st.token=tok; st.ip_ready=true;
 stopped=stops; real_station_poll(&r); assert(st.maintenance && stops==stopped);
 /* A lost promoted candidate is cleaned up even after the owner slot retires. */
 r=fixture(); r.tx.state=WIFI_TX_COMMITTED; occupied=true; memset(&st,0,sizeof st); st.token=tok; st.failed=true;
 real_station_poll(&r); assert(stops==stopped+1); active=false; st.finished=true; st.cleanup_ok=true;
 real_station_poll(&r); assert(!occupied);
 puts("real owner radio arbitration tests passed");return 0;
}
