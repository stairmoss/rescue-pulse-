#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "driver/i2c_master.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize the shared I2C master bus (SCL=GPIO8, SDA=GPIO9 by default).
 *        Safe to call once; subsequent calls return ESP_OK.
 */
esp_err_t i2c_bus_init(int scl_gpio, int sda_gpio, uint32_t clk_speed_hz);

/**
 * @brief Add an I2C device to the shared master bus.
 */
esp_err_t i2c_bus_add_device(uint16_t dev_addr, uint32_t clk_speed_hz, i2c_master_dev_handle_t *out_handle);

/**
 * @brief Thread-safe register write on the shared I2C bus.
 */
esp_err_t i2c_bus_write_reg(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t val);

/**
 * @brief Thread-safe register read on the shared I2C bus.
 */
esp_err_t i2c_bus_read_regs(i2c_master_dev_handle_t dev, uint8_t start_reg, uint8_t *buf, size_t len);

/**
 * @brief Probe a 7-bit address on the shared I2C bus.
 */
bool i2c_bus_probe(uint8_t dev_addr);

/**
 * @brief Scan all standard 7-bit I2C addresses (0x08..0x77) and log found devices.
 */
void i2c_bus_scan(void);

/**
 * @brief Recover a stuck I2C bus by toggling SCL 9 times + STOP condition.
 */
esp_err_t i2c_bus_recover(void);

#ifdef __cplusplus
}
#endif
