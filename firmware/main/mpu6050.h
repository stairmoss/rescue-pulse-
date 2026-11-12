#pragma once

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool connected;
    float accel_x_g;
    float accel_y_g;
    float accel_z_g;
    float gyro_x_dps;
    float gyro_y_dps;
    float gyro_z_dps;
    float motion_delta_mg;
    bool excessive_motion;
} mpu6050_data_t;

esp_err_t mpu6050_init(float motion_threshold_mg);
esp_err_t mpu6050_read(mpu6050_data_t *out_data);

#ifdef __cplusplus
}
#endif
