#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool connected;
    bool finger_detected;
    float bpm;
    float spo2;
    uint32_t ir_raw;
    uint32_t red_raw;
    bool abnormal_hr;
} max3010x_data_t;

esp_err_t max3010x_init(int hr_low_bpm, int hr_high_bpm, int spo2_low_pct);
esp_err_t max3010x_poll(max3010x_data_t *out_data);

#ifdef __cplusplus
}
#endif
