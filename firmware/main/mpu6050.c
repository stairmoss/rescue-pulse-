#include "mpu6050.h"
#include "i2c_bus.h"

#include <math.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "mpu6050";

#define MPU6050_ADDR_PRIMARY   0x68
#define MPU6050_ADDR_ALT       0x69
#define MPU6050_REG_PWR_MGMT_1 0x6B
#define MPU6050_REG_SMPLRT_DIV 0x19
#define MPU6050_REG_CONFIG     0x1A
#define MPU6050_REG_GYRO_CFG   0x1B
#define MPU6050_REG_ACCEL_CFG  0x1C
#define MPU6050_REG_ACCEL_XOUT 0x3B
#define MPU6050_REG_WHO_AM_I   0x75

static i2c_master_dev_handle_t s_mpu_dev = NULL;
static bool s_mpu_ready = false;
static float s_motion_threshold_mg = 450.0f;
static float s_prev_mag_g = 1.0f;

esp_err_t mpu6050_init(float motion_threshold_mg)
{
    s_motion_threshold_mg = motion_threshold_mg > 0 ? motion_threshold_mg : 450.0f;

    uint8_t addr = MPU6050_ADDR_PRIMARY;
    if (!i2c_bus_probe(addr)) {
        if (i2c_bus_probe(MPU6050_ADDR_ALT)) {
            addr = MPU6050_ADDR_ALT;
        } else {
            ESP_LOGW(TAG, "MPU6050 not detected at 0x68 or 0x69 on shared I2C bus");
            s_mpu_ready = false;
            return ESP_ERR_NOT_FOUND;
        }
    }

    esp_err_t err = i2c_bus_add_device(addr, 100000, &s_mpu_dev);
    if (err != ESP_OK) {
        return err;
    }

    uint8_t who_am_i = 0;
    err = i2c_bus_read_regs(s_mpu_dev, MPU6050_REG_WHO_AM_I, &who_am_i, 1);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to read WHO_AM_I: %s", esp_err_to_name(err));
        return err;
    }

    // Wake up MPU6050 (clear sleep bit)
    i2c_bus_write_reg(s_mpu_dev, MPU6050_REG_PWR_MGMT_1, 0x00);
    vTaskDelay(pdMS_TO_TICKS(50));

    // Sample rate 100 Hz, DLPF ~44 Hz, Accel +-4g (0x08), Gyro +-500 dps (0x08)
    i2c_bus_write_reg(s_mpu_dev, MPU6050_REG_SMPLRT_DIV, 0x09);
    i2c_bus_write_reg(s_mpu_dev, MPU6050_REG_CONFIG, 0x03);
    i2c_bus_write_reg(s_mpu_dev, MPU6050_REG_ACCEL_CFG, 0x08);
    i2c_bus_write_reg(s_mpu_dev, MPU6050_REG_GYRO_CFG, 0x08);

    s_mpu_ready = true;
    ESP_LOGI(TAG, "MPU6050 ready at 0x%02X (WHO_AM_I=0x%02X, threshold=%.0f mg)",
             addr, who_am_i, s_motion_threshold_mg);
    return ESP_OK;
}

esp_err_t mpu6050_read(mpu6050_data_t *out_data)
{
    if (out_data == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    *out_data = (mpu6050_data_t){0};
    if (!s_mpu_ready || s_mpu_dev == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t raw[14] = {0};
    esp_err_t err = i2c_bus_read_regs(s_mpu_dev, MPU6050_REG_ACCEL_XOUT, raw, sizeof(raw));
    if (err != ESP_OK) {
        return err;
    }

    int16_t ax = (int16_t)((raw[0] << 8) | raw[1]);
    int16_t ay = (int16_t)((raw[2] << 8) | raw[3]);
    int16_t az = (int16_t)((raw[4] << 8) | raw[5]);
    int16_t gx = (int16_t)((raw[8] << 8) | raw[9]);
    int16_t gy = (int16_t)((raw[10] << 8) | raw[11]);
    int16_t gz = (int16_t)((raw[12] << 8) | raw[13]);

    // +-4g => 8192 LSB/g; +-500 dps => 65.5 LSB/dps
    out_data->connected = true;
    out_data->accel_x_g = ax / 8192.0f;
    out_data->accel_y_g = ay / 8192.0f;
    out_data->accel_z_g = az / 8192.0f;
    out_data->gyro_x_dps = gx / 65.5f;
    out_data->gyro_y_dps = gy / 65.5f;
    out_data->gyro_z_dps = gz / 65.5f;

    float mag_g = sqrtf(out_data->accel_x_g * out_data->accel_x_g +
                        out_data->accel_y_g * out_data->accel_y_g +
                        out_data->accel_z_g * out_data->accel_z_g);
    float delta_from_1g_mg = fabsf(mag_g - 1.0f) * 1000.0f;
    float jerk_mg = fabsf(mag_g - s_prev_mag_g) * 1000.0f;
    s_prev_mag_g = mag_g;

    float gyro_mag = sqrtf(out_data->gyro_x_dps * out_data->gyro_x_dps +
                           out_data->gyro_y_dps * out_data->gyro_y_dps +
                           out_data->gyro_z_dps * out_data->gyro_z_dps);

    out_data->motion_delta_mg = fmaxf(delta_from_1g_mg, jerk_mg);
    out_data->excessive_motion = (out_data->motion_delta_mg > s_motion_threshold_mg) || (gyro_mag > 140.0f);

    return ESP_OK;
}
