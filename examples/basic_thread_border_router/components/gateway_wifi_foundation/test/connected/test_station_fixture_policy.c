#include "station_fixture_policy.h"
#include <assert.h>
int main(void) {
 station_fixture_policy_t s={0}; assert(station_fixture_begin(&s,100));
 assert(!station_fixture_begin(&s,101));
 assert(!station_fixture_observe(&s,102,false,true,true,true));
 assert(!station_fixture_observe(&s,103,true,false,true,true));
 assert(!station_fixture_observe(&s,104,true,true,false,true));
 assert(!station_fixture_observe(&s,105,true,true,true,false));
 assert(!station_fixture_timed_out(&s,45099));
 assert(station_fixture_timed_out(&s,45100));
 assert(!station_fixture_observe(&s,45100,true,true,true,true));
 station_fixture_finish(&s,false); assert(s.cleanup_failed); assert(!station_fixture_begin(&s,50000));
 station_fixture_policy_t a={0}; assert(station_fixture_begin(&a,3));
 assert(station_fixture_observe(&a,4,true,true,true,true));
 assert(!station_fixture_observe(&a,5,true,true,true,false)); /* IP loss */
 assert(!station_fixture_observe(&a,5,false,true,true,true)); /* link loss */
 station_fixture_finish(&a,true); assert(!a.cleanup_failed); assert(!station_fixture_begin(&a,6));
 return 0;
}
