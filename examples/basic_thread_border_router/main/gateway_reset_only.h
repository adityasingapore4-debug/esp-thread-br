#pragma once

#include "esp_err.h"

/* Starts OTBR's configured external-RCP instance only to complete the
 * existing durable reset cleanup. Normal runtime composition is not started. */
esp_err_t gateway_start_reset_only_external_rcp(void);
