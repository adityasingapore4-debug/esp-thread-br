#pragma once
#include <stdbool.h>

/* Only after a verified durable RESET_PENDING marker, before normal owners. */
bool gateway_wifi_reset_only_early(void);
