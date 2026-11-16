#pragma once

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize SIM800L GSM module on UART1 (RX=GPIO20, TX=GPIO21).
 */
esp_err_t sim800l_init(int rx_gpio, int tx_gpio, const char *default_phone);

/**
 * @brief Update emergency destination phone number at runtime.
 */
void sim800l_set_phone(const char *phone);

/**
 * @brief Check if SIM800L responded to AT handshake.
 */
bool sim800l_is_ready(void);

/**
 * @brief Send an SMS alert (rate-limited by internal cooldown unless forced).
 */
esp_err_t sim800l_send_sms(const char *message, bool force);

#ifdef __cplusplus
}
#endif
