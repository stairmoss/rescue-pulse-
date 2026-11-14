#pragma once

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize motor driver pins (IN1=GPIO0, IN2=GPIO1, IN3=GPIO2, IN4=GPIO3).
 */
esp_err_t motor_driver_init(int in1, int in2, int in3, int in4);

/**
 * @brief Trigger a non-blocking vibration alert pulse pattern.
 * @param cycles Number of vibrate-pause cycles.
 */
void motor_driver_vibrate_alert(int cycles);

/**
 * @brief Turn motor driver vibration on or off immediately.
 */
void motor_driver_set_active(bool active);

/**
 * @brief Returns true if the motor driver is currently active/vibrating.
 */
bool motor_driver_is_active(void);

#ifdef __cplusplus
}
#endif
