#include "sim800l.h"

#include <stdio.h>
#include <string.h>
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "sim800l";

#define SIM800_UART_NUM UART_NUM_1
#define SIM800_BUF_SIZE 512
#define SMS_COOLDOWN_US (60LL * 1000000LL)

static bool s_ready = false;
static char s_phone[32] = "+10000000000";
static int64_t s_last_sms_us = 0;

static bool sim800_send_at(const char *cmd, const char *expect, int timeout_ms)
{
    uart_flush_input(SIM800_UART_NUM);
    uart_write_bytes(SIM800_UART_NUM, cmd, strlen(cmd));
    uart_write_bytes(SIM800_UART_NUM, "\r\n", 2);

    uint8_t rx_buf[256] = {0};
    int total = 0;
    int elapsed = 0;

    while (elapsed < timeout_ms && total < (int)sizeof(rx_buf) - 1) {
        int len = uart_read_bytes(SIM800_UART_NUM, rx_buf + total,
                                  sizeof(rx_buf) - 1 - total, pdMS_TO_TICKS(100));
        if (len > 0) {
            total += len;
            rx_buf[total] = '\0';
            if (expect && strstr((char *)rx_buf, expect) != NULL) {
                return true;
            }
        }
        elapsed += 100;
    }
    return false;
}

esp_err_t sim800l_init(int rx_gpio, int tx_gpio, const char *default_phone)
{
    if (default_phone && strlen(default_phone) > 0) {
        snprintf(s_phone, sizeof(s_phone), "%s", default_phone);
    }

    uart_config_t uart_cfg = {
        .baud_rate = 9600,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    esp_err_t err = uart_driver_install(SIM800_UART_NUM, SIM800_BUF_SIZE, SIM800_BUF_SIZE, 0, NULL, 0);
    if (err != ESP_OK) {
        return err;
    }
    err = uart_param_config(SIM800_UART_NUM, &uart_cfg);
    if (err != ESP_OK) {
        return err;
    }
    err = uart_set_pin(SIM800_UART_NUM, tx_gpio, rx_gpio, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (err != ESP_OK) {
        return err;
    }

    vTaskDelay(pdMS_TO_TICKS(400));
    s_ready = sim800_send_at("AT", "OK", 1500);
    if (s_ready) {
        sim800_send_at("ATE0", "OK", 1000);
        sim800_send_at("AT+CMGF=1", "OK", 1000);
        ESP_LOGI(TAG, "SIM800L ready on RX=GPIO%d, TX=GPIO%d", rx_gpio, tx_gpio);
    } else {
        ESP_LOGW(TAG, "SIM800L did not respond to AT on RX=GPIO%d, TX=GPIO%d (will retry on SMS)",
                 rx_gpio, tx_gpio);
    }

    return ESP_OK;
}

void sim800l_set_phone(const char *phone)
{
    if (phone && strlen(phone) > 3) {
        snprintf(s_phone, sizeof(s_phone), "%s", phone);
    }
}

bool sim800l_is_ready(void)
{
    return s_ready;
}

esp_err_t sim800l_send_sms(const char *message, bool force)
{
    if (!message || strlen(message) == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    int64_t now = esp_timer_get_time();
    if (!force && s_last_sms_us > 0 && (now - s_last_sms_us) < SMS_COOLDOWN_US) {
        return ESP_ERR_INVALID_STATE;
    }

    if (!s_ready) {
        s_ready = sim800_send_at("AT", "OK", 1000);
        if (!s_ready) {
            return ESP_ERR_NOT_FOUND;
        }
        sim800_send_at("AT+CMGF=1", "OK", 1000);
    }

    char cmd[64];
    snprintf(cmd, sizeof(cmd), "AT+CMGS=\"%s\"", s_phone);
    if (!sim800_send_at(cmd, ">", 2000)) {
        ESP_LOGW(TAG, "SIM800L SMS prompt failed for %s", s_phone);
        return ESP_FAIL;
    }

    uart_write_bytes(SIM800_UART_NUM, message, strlen(message));
    const uint8_t ctrl_z = 0x1A;
    uart_write_bytes(SIM800_UART_NUM, (const char *)&ctrl_z, 1);

    s_last_sms_us = now;
    ESP_LOGI(TAG, "Emergency SMS dispatched to %s: %s", s_phone, message);
    return ESP_OK;
}
