#include "motor_driver.h"

#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "motor_driver";

static int s_in1 = 0;
static int s_in2 = 1;
static int s_in3 = 2;
static int s_in4 = 3;
static volatile bool s_active = false;
static volatile int s_pending_cycles = 0;
static TaskHandle_t s_motor_task = NULL;

static void motor_drive_pins(bool ch_a_fwd, bool ch_b_fwd, bool enable)
{
    if (!enable) {
        gpio_set_level(s_in1, 0);
        gpio_set_level(s_in2, 0);
        gpio_set_level(s_in3, 0);
        gpio_set_level(s_in4, 0);
        return;
    }

    gpio_set_level(s_in1, ch_a_fwd ? 1 : 0);
    gpio_set_level(s_in2, ch_a_fwd ? 0 : 1);
    gpio_set_level(s_in3, ch_b_fwd ? 1 : 0);
    gpio_set_level(s_in4, ch_b_fwd ? 0 : 1);
}

static void motor_alert_task(void *arg)
{
    (void)arg;
    bool polarity = true;
    while (1) {
        if (s_pending_cycles > 0) {
            s_active = true;
            while (s_pending_cycles > 0) {
                motor_drive_pins(polarity, polarity, true);
                vTaskDelay(pdMS_TO_TICKS(180));
                motor_drive_pins(false, false, false);
                vTaskDelay(pdMS_TO_TICKS(100));
                polarity = !polarity;
                s_pending_cycles--;
            }
            s_active = false;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

esp_err_t motor_driver_init(int in1, int in2, int in3, int in4)
{
    s_in1 = in1;
    s_in2 = in2;
    s_in3 = in3;
    s_in4 = in4;

    uint64_t mask = (1ULL << s_in1) | (1ULL << s_in2) | (1ULL << s_in3) | (1ULL << s_in4);
    gpio_config_t io_conf = {
        .pin_bit_mask = mask,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&io_conf);
    if (err != ESP_OK) {
        return err;
    }

    motor_drive_pins(false, false, false);

    if (s_motor_task == NULL) {
        xTaskCreate(motor_alert_task, "motor_alert", 2048, NULL, 4, &s_motor_task);
    }

    ESP_LOGI(TAG, "Motor driver initialized (IN1=%d, IN2=%d, IN3=%d, IN4=%d)",
             s_in1, s_in2, s_in3, s_in4);
    return ESP_OK;
}

void motor_driver_vibrate_alert(int cycles)
{
    if (cycles <= 0) {
        return;
    }
    if (s_pending_cycles < cycles) {
        s_pending_cycles = cycles;
    }
}

void motor_driver_set_active(bool active)
{
    s_pending_cycles = 0;
    s_active = active;
    motor_drive_pins(true, true, active);
}

bool motor_driver_is_active(void)
{
    return s_active;
}
