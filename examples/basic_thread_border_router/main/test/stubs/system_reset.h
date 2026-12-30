#pragma once
#include <stdbool.h>
bool system_reset_resume_pending_with_owners(bool (*wifi_cleanup)(void),
                                             bool (*thread_cleanup)(void));
