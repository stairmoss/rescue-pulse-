#include "i2c_bus.h"

#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "rom/ets_sys.h"

static const char *TAG = "i2c_bus";

static i2c_master_bus_handle_t s_bus_handle = NULL;
static SemaphoreHandle_t s_bus_mutex = NULL;
static int s_scl_gpio = 8;
static int s_sda_gpio = 9;
static uint32_t s_default_clk = 100000;

esp_err_t i2c_bus_init(int scl_gpio, int sda_gpio, uint32_t clk_speed_hz)
{
    if (s_bus_handle != NULL) {
        return ESP_OK;
    }

    s_scl_gpio = scl_gpio;
    s_sda_gpio = sda_gpio;
    s_default_clk = clk_speed_hz > 0 ? clk_speed_hz : 100000;

    if (s_bus_mutex == NULL) {
        s_bus_mutex = xSemaphoreCreateMutex();
        if (s_bus_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = s_sda_gpio,
        .scl_io_num = s_scl_gpio,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags = {
            .enable_internal_pullup = true,
        },
    };

    esp_err_t err = i2c_new_master_bus(&bus_cfg, &s_bus_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create I2C master bus (SCL=%d, SDA=%d): %s",
                 s_scl_gpio, s_sda_gpio, esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "Shared I2C master bus initialized (SCL=GPIO%d, SDA=GPIO%d, %lu Hz)",
             s_scl_gpio, s_sda_gpio, (unsigned long)s_default_clk);
    return ESP_OK;
}

esp_err_t i2c_bus_add_device(uint16_t dev_addr, uint32_t clk_speed_hz, i2c_master_dev_handle_t *out_handle)
{
    if (s_bus_handle == NULL || out_handle == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = dev_addr,
        .scl_speed_hz = clk_speed_hz > 0 ? clk_speed_hz : s_default_clk,
    };

    return i2c_master_bus_add_device(s_bus_handle, &dev_cfg, out_handle);
}

esp_err_t i2c_bus_write_reg(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t val)
{
    if (dev == NULL || s_bus_mutex == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t payload[2] = {reg, val};
    if (xSemaphoreTake(s_bus_mutex, pdMS_TO_TICKS(200)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t err = i2c_master_transmit(dev, payload, sizeof(payload), 100);
    xSemaphoreGive(s_bus_mutex);
    return err;
}

esp_err_t i2c_bus_read_regs(i2c_master_dev_handle_t dev, uint8_t start_reg, uint8_t *buf, size_t len)
{
    if (dev == NULL || buf == NULL || len == 0 || s_bus_mutex == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (xSemaphoreTake(s_bus_mutex, pdMS_TO_TICKS(200)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t err = i2c_master_transmit_receive(dev, &start_reg, 1, buf, len, 100);
    xSemaphoreGive(s_bus_mutex);
    return err;
}

bool i2c_bus_probe(uint8_t dev_addr)
{
    if (s_bus_handle == NULL || s_bus_mutex == NULL) {
        return false;
    }

    if (xSemaphoreTake(s_bus_mutex, pdMS_TO_TICKS(200)) != pdTRUE) {
        return false;
    }
    esp_err_t err = i2c_master_probe(s_bus_handle, dev_addr, 50);
    xSemaphoreGive(s_bus_mutex);
    return (err == ESP_OK);
}

void i2c_bus_scan(void)
{
    ESP_LOGI(TAG, "Scanning shared I2C bus (SCL=GPIO%d, SDA=GPIO%d)...", s_scl_gpio, s_sda_gpio);
    int found = 0;
    for (uint8_t addr = 0x08; addr <= 0x77; addr++) {
        if (i2c_bus_probe(addr)) {
            const char *name = "Unknown";
            if (addr == 0x57) {
                name = "MAX3010x Heart Rate / SpO2";
            } else if (addr == 0x68 || addr == 0x69) {
                name = "MPU6050 Accel/Gyro";
            }
            ESP_LOGI(TAG, "  -> Found I2C device at 0x%02X (%s)", addr, name);
            found++;
        }
    }
    if (found == 0) {
        ESP_LOGW(TAG, "No I2C devices found! Check wiring and pull-up resistors on GPIO%d/GPIO%d.",
                 s_scl_gpio, s_sda_gpio);
    }
}

esp_err_t i2c_bus_recover(void)
{
    if (s_bus_mutex == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xSemaphoreTake(s_bus_mutex, pdMS_TO_TICKS(500)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    ESP_LOGW(TAG, "Attempting I2C bus recovery on SCL=GPIO%d, SDA=GPIO%d", s_scl_gpio, s_sda_gpio);
    if (s_bus_handle != NULL) {
        i2c_del_master_bus(s_bus_handle);
        s_bus_handle = NULL;
    }

    gpio_set_direction(s_scl_gpio, GPIO_MODE_OUTPUT_OD);
    gpio_set_direction(s_sda_gpio, GPIO_MODE_OUTPUT_OD);
    gpio_set_pull_mode(s_scl_gpio, GPIO_PULLUP_ONLY);
    gpio_set_pull_mode(s_sda_gpio, GPIO_PULLUP_ONLY);

    gpio_set_level(s_sda_gpio, 1);
    for (int i = 0; i < 9; i++) {
        gpio_set_level(s_scl_gpio, 0);
        ets_delay_us(5);
        gpio_set_level(s_scl_gpio, 1);
        ets_delay_us(5);
    }
    // STOP condition
    gpio_set_level(s_sda_gpio, 0);
    ets_delay_us(5);
    gpio_set_level(s_scl_gpio, 1);
    ets_delay_us(5);
    gpio_set_level(s_sda_gpio, 1);

    xSemaphoreGive(s_bus_mutex);

    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = s_sda_gpio,
        .scl_io_num = s_scl_gpio,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags = {
            .enable_internal_pullup = true,
        },
    };
    return i2c_new_master_bus(&bus_cfg, &s_bus_handle);
}
