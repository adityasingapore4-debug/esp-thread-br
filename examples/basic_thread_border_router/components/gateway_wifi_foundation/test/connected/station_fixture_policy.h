#pragma once
#include <stdbool.h>
#include <stdint.h>
/* Development fixture only. A raw SDK event is never an observation. */
typedef struct { bool attempted, active, connected, cleanup_failed; uint64_t started_ms; } station_fixture_policy_t;
static inline bool station_fixture_begin(station_fixture_policy_t *s, uint64_t now)
{
    if (!s || s->attempted) return false;
    s->attempted = true; s->active = true; s->started_ms = now; return true;
}
static inline bool station_fixture_timed_out(const station_fixture_policy_t *s, uint64_t now)
{
    return !s || !s->active || now < s->started_ms || now - s->started_ms >= 45000u;
}
static inline bool station_fixture_observe(station_fixture_policy_t *s, uint64_t now,
                                            bool association_matches, bool dhcp_started,
                                            bool netif_up, bool usable_ipv4)
{
    if (station_fixture_timed_out(s, now) || !association_matches || !dhcp_started ||
        !netif_up || !usable_ipv4) return false;
    s->connected = true; return true;
}
static inline void station_fixture_finish(station_fixture_policy_t *s, bool cleanup_ok)
{
    if (s) { s->active = false; s->connected = false; s->cleanup_failed = !cleanup_ok; }
}
