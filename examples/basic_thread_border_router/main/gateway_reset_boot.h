#pragma once
#include <stdbool.h>

/* Called after successful NVS initialization, before product composition. */
bool gateway_reset_boot_allows_normal(bool (*wifi_cleanup)(void),
                                      bool (*thread_cleanup)(void));
