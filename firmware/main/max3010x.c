#include "max3010x.h"
#include "i2c_bus.h"

#include <math.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "max3010x";

#define MAX3010X_ADDR          0x57
#define MAX3010X_REG_INTR_ST1  0x00
#define MAX3010X_REG_FIFO_WR   0x04
#define MAX3010X_REG_OVF_CNT   0x05
#define MAX3010X_REG_FIFO_RD   0x06
#define MAX3010X_REG_FIFO_DATA 0x07
#define MAX3010X_REG_FIFO_CFG  0x08
#define MAX3010X_REG_MODE_CFG  0x09
#define MAX3010X_REG_SPO2_CFG  0x0A
#define MAX3010X_REG_LED1_PA   0x0C
#define MAX3010X_REG_LED2_PA   0x0D
#define MAX3010X_REG_PART_ID   0xFF

#define FINGER_IR_THRESHOLD    35000U
#define BEAT_WINDOW_SIZE       4

static i2c_master_dev_handle_t s_max_dev = NULL;
static bool s_max_ready = false;
static int s_hr_low = 50;
static int s_hr_high = 125;
static int s_spo2_low = 90;

// Signal processing state
static float s_ir_dc = 0.0f;
static float s_red_dc = 0.0f;
static float s_prev_ac = 0.0f;
static bool s_rising = false;
static int64_t s_last_beat_us = 0;
static float s_bpm_buf[BEAT_WINDOW_SIZE] = {0};
static int s_bpm_idx = 0;
static float s_current_bpm = 0.0f;
static float s_current_spo2 = 0.0f;

esp_err_t max3010x_init(int hr_low_bpm, int hr_high_bpm, int spo2_low_pct)
{
    s_hr_low = hr_low_bpm;
    s_hr_high = hr_high_bpm;
    s_spo2_low = spo2_low_pct;

    if (!i2c_bus_probe(MAX3010X_ADDR)) {
        ESP_LOGW(TAG, "MAX3010x not detected at 0x%02X on shared I2C bus", MAX3010X_ADDR);
        s_max_ready = false;
        return ESP_ERR_NOT_FOUND;
    }

    esp_err_t err = i2c_bus_add_device(MAX3010X_ADDR, 100000, &s_max_dev);
    if (err != ESP_OK) {
        return err;
    }

    uint8_t part_id = 0;
    i2c_bus_read_regs(s_max_dev, MAX3010X_REG_PART_ID, &part_id, 1);

    // Reset sensor
    i2c_bus_write_reg(s_max_dev, MAX3010X_REG_MODE_CFG, 0x40);
    vTaskDelay(pdMS_TO_TICKS(50));

    // Clear FIFO pointers
    i2c_bus_write_reg(s_max_dev, MAX3010X_REG_FIFO_WR, 0x00);
    i2c_bus_write_reg(s_max_dev, MAX3010X_REG_OVF_CNT, 0x00);
    i2c_bus_write_reg(s_max_dev, MAX3010X_REG_FIFO_RD, 0x00);

    // FIFO config: sample avg = 4, FIFO rollover enabled
    i2c_bus_write_reg(s_max_dev, MAX3010X_REG_FIFO_CFG, 0x50);
    // SpO2 mode (Red + IR LEDs)
    i2c_bus_write_reg(s_max_dev, MAX3010X_REG_MODE_CFG, 0x03);
    // SpO2 config: ADC range 4096nA, 100 samples/sec, 411us pulse width
    i2c_bus_write_reg(s_max_dev, MAX3010X_REG_SPO2_CFG, 0x27);
    // LED pulse amplitude (~7.2 mA)
    i2c_bus_write_reg(s_max_dev, MAX3010X_REG_LED1_PA, 0x24);
    i2c_bus_write_reg(s_max_dev, MAX3010X_REG_LED2_PA, 0x24);

    s_max_ready = true;
    ESP_LOGI(TAG, "MAX3010x ready at 0x%02X (PART_ID=0x%02X)", MAX3010X_ADDR, part_id);
    return ESP_OK;
}

esp_err_t max3010x_poll(max3010x_data_t *out_data)
{
    if (out_data == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    *out_data = (max3010x_data_t){0};
    if (!s_max_ready || s_max_dev == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t wr_ptr = 0, rd_ptr = 0;
    esp_err_t err = i2c_bus_read_regs(s_max_dev, MAX3010X_REG_FIFO_WR, &wr_ptr, 1);
    if (err != ESP_OK) {
        return err;
    }
    err = i2c_bus_read_regs(s_max_dev, MAX3010X_REG_FIFO_RD, &rd_ptr, 1);
    if (err != ESP_OK) {
        return err;
    }

    int samples = (int)(wr_ptr - rd_ptr);
    if (samples < 0) {
        samples += 32;
    }
    if (samples == 0) {
        samples = 1;
    }
    if (samples > 8) {
        samples = 8;
    }

    uint32_t latest_red = 0;
    uint32_t latest_ir = 0;

    for (int i = 0; i < samples; i++) {
        uint8_t raw[6] = {0};
        err = i2c_bus_read_regs(s_max_dev, MAX3010X_REG_FIFO_DATA, raw, sizeof(raw));
        if (err != ESP_OK) {
            return err;
        }

        uint32_t red = (((uint32_t)raw[0] << 16) | ((uint32_t)raw[1] << 8) | raw[2]) & 0x3FFFF;
        uint32_t ir  = (((uint32_t)raw[3] << 16) | ((uint32_t)raw[4] << 8) | raw[5]) & 0x3FFFF;
        latest_red = red;
        latest_ir = ir;

        if (ir < FINGER_IR_THRESHOLD) {
            s_ir_dc = (float)ir;
            s_red_dc = (float)red;
            s_current_bpm = 0.0f;
            s_current_spo2 = 0.0f;
            s_last_beat_us = 0;
            continue;
        }

        // Exponential DC tracking
        s_ir_dc = (s_ir_dc == 0.0f) ? (float)ir : (0.95f * s_ir_dc + 0.05f * (float)ir);
        s_red_dc = (s_red_dc == 0.0f) ? (float)red : (0.95f * s_red_dc + 0.05f * (float)red);

        float ir_ac = (float)ir - s_ir_dc;
        float red_ac = (float)red - s_red_dc;

        // Peak detection on negative-slope zero/peak crossing
        if (ir_ac > s_prev_ac && ir_ac > 35.0f) {
            s_rising = true;
        } else if (s_rising && ir_ac < s_prev_ac) {
            s_rising = false;
            int64_t now_us = esp_timer_get_time();
            if (s_last_beat_us > 0) {
                int64_t delta_us = now_us - s_last_beat_us;
                float inst_bpm = 60000000.0f / (float)delta_us;
                if (inst_bpm >= 35.0f && inst_bpm <= 200.0f) {
                    s_bpm_buf[s_bpm_idx] = inst_bpm;
                    s_bpm_idx = (s_bpm_idx + 1) % BEAT_WINDOW_SIZE;

                    float sum = 0.0f;
                    int count = 0;
                    for (int k = 0; k < BEAT_WINDOW_SIZE; k++) {
                        if (s_bpm_buf[k] > 0.0f) {
                            sum += s_bpm_buf[k];
                            count++;
                        }
                    }
                    if (count > 0) {
                        s_current_bpm = sum / (float)count;
                    }
                }
            }
            s_last_beat_us = now_us;

            // Empirical SpO2 estimate from AC/DC ratio
            if (s_ir_dc > 1.0f && s_red_dc > 1.0f && fabsf(ir_ac) > 1.0f) {
                float r_ratio = (fabsf(red_ac) / s_red_dc) / (fabsf(ir_ac) / s_ir_dc);
                float spo2_est = 110.0f - 25.0f * r_ratio;
                if (spo2_est > 100.0f) spo2_est = 99.5f;
                if (spo2_est < 70.0f) spo2_est = 70.0f;
                s_current_spo2 = (s_current_spo2 == 0.0f) ? spo2_est : (0.8f * s_current_spo2 + 0.2f * spo2_est);
            }
        }
        s_prev_ac = ir_ac;
    }

    out_data->connected = true;
    out_data->ir_raw = latest_ir;
    out_data->red_raw = latest_red;
    out_data->finger_detected = (latest_ir >= FINGER_IR_THRESHOLD);
    out_data->bpm = out_data->finger_detected ? s_current_bpm : 0.0f;
    out_data->spo2 = out_data->finger_detected ? s_current_spo2 : 0.0f;
    out_data->abnormal_hr = out_data->finger_detected &&
                            ((s_current_bpm > 0.0f && (s_current_bpm < s_hr_low || s_current_bpm > s_hr_high)) ||
                             (s_current_spo2 > 0.0f && s_current_spo2 < s_spo2_low));

    return ESP_OK;
}
