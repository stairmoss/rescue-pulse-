#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char ssid[33];
    char password[65];
    char server_url[128];
    char emergency_phone[32];
} wifi_manager_config_t;

/**
 * @brief Start built-in WiFi Manager:
 *        - Loads saved WiFi credentials from NVS
 *        - Connects in STA mode, or starts SoftAP captive portal ("ResuePlu-Setup")
 *        - Starts UDP auto-discovery responder on discovery_port so Flask finds ESP32 automatically
 */
esp_err_t wifi_manager_start(const char *ap_ssid, int discovery_port);

bool wifi_manager_is_connected(void);
void wifi_manager_get_ip(char *out_ip, size_t max_len);
void wifi_manager_get_config(wifi_manager_config_t *out_cfg);
esp_err_t wifi_manager_save_config(const wifi_manager_config_t *cfg);

#ifdef __cplusplus
}
#endif
