#include <math.h>
#include <stdio.h>
#include <string.h>
#include "cJSON.h"
#include "esp_http_client.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#include "i2c_bus.h"
#include "max3010x.h"
#include "motor_driver.h"
#include "mpu6050.h"
#include "sim800l.h"
#include "wifi_manager.h"

static const char *TAG = "resueplu_main";

typedef struct {
    max3010x_data_t hr;
    mpu6050_data_t imu;
    bool motor_active;
    bool sim800_ready;
    char overdose_level[16];
    char alert_reason[96];
    uint32_t uptime_sec;
} system_telemetry_t;

static system_telemetry_t s_telemetry = {0};
static SemaphoreHandle_t s_telem_mutex = NULL;

static void build_telemetry_json(char *out_buf, size_t max_len)
{
    system_telemetry_t snap;
    xSemaphoreTake(s_telem_mutex, portMAX_DELAY);
    snap = s_telemetry;
    xSemaphoreGive(s_telem_mutex);

    char ip[32];
    wifi_manager_get_ip(ip, sizeof(ip));

    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "device", "resueplu-esp32");
    cJSON_AddStringToObject(root, "ip", ip);
    cJSON_AddNumberToObject(root, "uptime_sec", snap.uptime_sec);

    cJSON_AddBoolToObject(root, "max3010x_connected", snap.hr.connected);
    cJSON_AddBoolToObject(root, "finger_detected", snap.hr.finger_detected);
    cJSON_AddNumberToObject(root, "bpm", roundf(snap.hr.bpm * 10.0f) / 10.0f);
    cJSON_AddNumberToObject(root, "spo2", roundf(snap.hr.spo2 * 10.0f) / 10.0f);
    cJSON_AddNumberToObject(root, "ir_raw", snap.hr.ir_raw);
    cJSON_AddNumberToObject(root, "red_raw", snap.hr.red_raw);
    cJSON_AddBoolToObject(root, "abnormal_hr", snap.hr.abnormal_hr);

    cJSON_AddBoolToObject(root, "mpu6050_connected", snap.imu.connected);
    cJSON_AddNumberToObject(root, "accel_x_g", roundf(snap.imu.accel_x_g * 1000.0f) / 1000.0f);
    cJSON_AddNumberToObject(root, "accel_y_g", roundf(snap.imu.accel_y_g * 1000.0f) / 1000.0f);
    cJSON_AddNumberToObject(root, "accel_z_g", roundf(snap.imu.accel_z_g * 1000.0f) / 1000.0f);
    cJSON_AddNumberToObject(root, "gyro_x_dps", roundf(snap.imu.gyro_x_dps * 10.0f) / 10.0f);
    cJSON_AddNumberToObject(root, "gyro_y_dps", roundf(snap.imu.gyro_y_dps * 10.0f) / 10.0f);
    cJSON_AddNumberToObject(root, "gyro_z_dps", roundf(snap.imu.gyro_z_dps * 10.0f) / 10.0f);
    cJSON_AddNumberToObject(root, "motion_delta_mg", roundf(snap.imu.motion_delta_mg * 10.0f) / 10.0f);
    cJSON_AddBoolToObject(root, "excessive_motion", snap.imu.excessive_motion);

    cJSON_AddBoolToObject(root, "motor_active", snap.motor_active);
    cJSON_AddBoolToObject(root, "sim800_ready", snap.sim800_ready);
    cJSON_AddStringToObject(root, "overdose_level", snap.overdose_level);
    cJSON_AddStringToObject(root, "alert_reason", snap.alert_reason);

    cJSON_PrintPreallocated(root, out_buf, (int)max_len, 0);
    cJSON_Delete(root);
}

static esp_err_t http_get_telemetry(httpd_req_t *req)
{
    char buf[768];
    build_telemetry_json(buf, sizeof(buf));
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_sendstr(req, buf);
    return ESP_OK;
}

static esp_err_t http_post_motor(httpd_req_t *req)
{
    char body[128] = {0};
    int len = httpd_req_recv(req, body, sizeof(body) - 1);
    if (len > 0) {
        cJSON *json = cJSON_Parse(body);
        if (json) {
            cJSON *pulse = cJSON_GetObjectItem(json, "pulse");
            cJSON *active = cJSON_GetObjectItem(json, "active");
            if (cJSON_IsNumber(pulse)) {
                motor_driver_vibrate_alert(pulse->valueint);
            } else if (cJSON_IsBool(active)) {
                motor_driver_set_active(cJSON_IsTrue(active));
            }
            cJSON_Delete(json);
        }
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_sendstr(req, "{\"ok\":true}");
    return ESP_OK;
}

static esp_err_t http_post_sms(httpd_req_t *req)
{
    char body[256] = {0};
    int len = httpd_req_recv(req, body, sizeof(body) - 1);
    esp_err_t sms_err = ESP_ERR_INVALID_ARG;
    if (len > 0) {
        cJSON *json = cJSON_Parse(body);
        if (json) {
            cJSON *phone = cJSON_GetObjectItem(json, "phone");
            if (cJSON_IsString(phone) && strlen(phone->valuestring) > 3) {
                sim800l_set_phone(phone->valuestring);
            }
            cJSON *msg = cJSON_GetObjectItem(json, "message");
            if (cJSON_IsString(msg)) {
                sms_err = sim800l_send_sms(msg->valuestring, true);
            }
            cJSON_Delete(json);
        }
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_sendstr(req, sms_err == ESP_OK ? "{\"sent\":true}" : "{\"sent\":false}");
    return ESP_OK;
}

static esp_err_t http_post_config(httpd_req_t *req)
{
    char body[256] = {0};
    int len = httpd_req_recv(req, body, sizeof(body) - 1);
    if (len > 0) {
        cJSON *json = cJSON_Parse(body);
        if (json) {
            cJSON *phone = cJSON_GetObjectItem(json, "phone");
            if (cJSON_IsString(phone) && strlen(phone->valuestring) > 3) {
                sim800l_set_phone(phone->valuestring);
                wifi_manager_config_t cfg;
                wifi_manager_get_config(&cfg);
                snprintf(cfg.emergency_phone, sizeof(cfg.emergency_phone), "%s", phone->valuestring);
                wifi_manager_save_config(&cfg);
            }
            cJSON_Delete(json);
        }
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_sendstr(req, "{\"ok\":true}");
    return ESP_OK;
}

static void start_device_http_server(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    httpd_handle_t server = NULL;
    if (httpd_start(&server, &config) == ESP_OK) {
        httpd_uri_t u_tel = {.uri = "/api/telemetry", .method = HTTP_GET, .handler = http_get_telemetry};
        httpd_uri_t u_mot = {.uri = "/api/motor", .method = HTTP_POST, .handler = http_post_motor};
        httpd_uri_t u_sms = {.uri = "/api/sms", .method = HTTP_POST, .handler = http_post_sms};
        httpd_uri_t u_cfg = {.uri = "/api/config", .method = HTTP_POST, .handler = http_post_config};
        httpd_register_uri_handler(server, &u_tel);
        httpd_register_uri_handler(server, &u_mot);
        httpd_register_uri_handler(server, &u_sms);
        httpd_register_uri_handler(server, &u_cfg);
        ESP_LOGI(TAG, "Device REST API started on port 80");
    }
}

static void sensor_monitor_task(void *arg)
{
    (void)arg;
    int i2c_err_streak = 0;

    while (1) {
        max3010x_data_t hr_data = {0};
        mpu6050_data_t imu_data = {0};

        esp_err_t hr_err = max3010x_poll(&hr_data);
        esp_err_t imu_err = mpu6050_read(&imu_data);

        if ((hr_err != ESP_OK && hr_err != ESP_ERR_INVALID_STATE) ||
            (imu_err != ESP_OK && imu_err != ESP_ERR_INVALID_STATE)) {
            i2c_err_streak++;
            if (i2c_err_streak >= 10) {
                i2c_bus_recover();
                max3010x_init(CONFIG_RESUEPLU_HR_LOW_BPM, CONFIG_RESUEPLU_HR_HIGH_BPM, CONFIG_RESUEPLU_SPO2_LOW_PCT);
                mpu6050_init((float)(CONFIG_RESUEPLU_MOTION_THRESHOLD_MG - 1000));
                i2c_err_streak = 0;
            }
        } else {
            i2c_err_streak = 0;
        }

        const char *level = "NORMAL";
        char reason[96] = "All vitals and motion within baseline";

        if (hr_data.abnormal_hr && imu_data.excessive_motion) {
            level = "CRITICAL";
            snprintf(reason, sizeof(reason),
                     "Overdose distress: abnormal HR (%.0f BPM) + excessive motion", hr_data.bpm);
            motor_driver_vibrate_alert(8);
            sim800l_send_sms("RESUEPLU CRITICAL: Abnormal HR and excessive motion detected!", false);
        } else if (hr_data.abnormal_hr) {
            level = "CRITICAL";
            snprintf(reason, sizeof(reason),
                     "Abnormal vitals: HR=%.0f BPM, SpO2=%.0f%%", hr_data.bpm, hr_data.spo2);
            motor_driver_vibrate_alert(6);
            sim800l_send_sms("RESUEPLU ALERT: Abnormal heart rate / SpO2 overdose risk!", false);
        } else if (imu_data.excessive_motion) {
            level = "WARNING";
            snprintf(reason, sizeof(reason),
                     "Excessive movement detected (%.0f mg)", imu_data.motion_delta_mg);
            motor_driver_vibrate_alert(4);
        }

        xSemaphoreTake(s_telem_mutex, portMAX_DELAY);
        s_telemetry.hr = hr_data;
        s_telemetry.imu = imu_data;
        s_telemetry.motor_active = motor_driver_is_active();
        s_telemetry.sim800_ready = sim800l_is_ready();
        snprintf(s_telemetry.overdose_level, sizeof(s_telemetry.overdose_level), "%s", level);
        snprintf(s_telemetry.alert_reason, sizeof(s_telemetry.alert_reason), "%s", reason);
        s_telemetry.uptime_sec = (uint32_t)(xTaskGetTickCount() / configTICK_RATE_HZ);
        xSemaphoreGive(s_telem_mutex);

        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

static void telemetry_broadcast_task(void *arg)
{
    (void)arg;
    int udp_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    int bcast = 1;
    if (udp_sock >= 0) {
        setsockopt(udp_sock, SOL_SOCKET, SO_BROADCAST, &bcast, sizeof(bcast));
    }

    struct sockaddr_in dest = {
        .sin_family = AF_INET,
        .sin_port = htons(CONFIG_RESUEPLU_UDP_DISCOVERY_PORT),
        .sin_addr.s_addr = htonl(INADDR_BROADCAST),
    };

    wifi_manager_config_t cfg;
    wifi_manager_get_config(&cfg);

    while (1) {
        if (wifi_manager_is_connected()) {
            char json_buf[768];
            build_telemetry_json(json_buf, sizeof(json_buf));

            if (udp_sock >= 0) {
                sendto(udp_sock, json_buf, strlen(json_buf), 0,
                       (struct sockaddr *)&dest, sizeof(dest));
            }

            if (strlen(cfg.server_url) > 7) {
                char post_url[160];
                snprintf(post_url, sizeof(post_url), "%s/api/telemetry/ingest", cfg.server_url);
                esp_http_client_config_t http_cfg = {
                    .url = post_url,
                    .method = HTTP_METHOD_POST,
                    .timeout_ms = 1500,
                };
                esp_http_client_handle_t client = esp_http_client_init(&http_cfg);
                if (client) {
                    esp_http_client_set_header(client, "Content-Type", "application/json");
                    esp_http_client_set_post_field(client, json_buf, strlen(json_buf));
                    esp_http_client_perform(client);
                    esp_http_client_cleanup(client);
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    s_telem_mutex = xSemaphoreCreateMutex();

    // 1. Shared I2C Bus (SCL=GPIO8, SDA=GPIO9) for MAX3010x + MPU6050
    ESP_ERROR_CHECK(i2c_bus_init(CONFIG_RESUEPLU_I2C_SCL_GPIO, CONFIG_RESUEPLU_I2C_SDA_GPIO, 100000));
    i2c_bus_scan();

    max3010x_init(CONFIG_RESUEPLU_HR_LOW_BPM, CONFIG_RESUEPLU_HR_HIGH_BPM, CONFIG_RESUEPLU_SPO2_LOW_PCT);
    mpu6050_init((float)(CONFIG_RESUEPLU_MOTION_THRESHOLD_MG - 1000));

    // 2. Motor Driver (IN1=0, IN2=1, IN3=2, IN4=3)
    ESP_ERROR_CHECK(motor_driver_init(CONFIG_RESUEPLU_MOTOR_IN1_GPIO, CONFIG_RESUEPLU_MOTOR_IN2_GPIO,
                                      CONFIG_RESUEPLU_MOTOR_IN3_GPIO, CONFIG_RESUEPLU_MOTOR_IN4_GPIO));

    // 3. SIM800L GSM Module (RX=20, TX=21)
    sim800l_init(CONFIG_RESUEPLU_SIM800_RX_GPIO, CONFIG_RESUEPLU_SIM800_TX_GPIO, CONFIG_RESUEPLU_EMERGENCY_PHONE);

    // 4. Built-in WiFi Manager + Auto-Discovery
    wifi_manager_start(CONFIG_RESUEPLU_AP_SSID, CONFIG_RESUEPLU_UDP_DISCOVERY_PORT);

    wifi_manager_config_t cfg;
    wifi_manager_get_config(&cfg);
    if (strlen(cfg.emergency_phone) > 3) {
        sim800l_set_phone(cfg.emergency_phone);
    }

    if (wifi_manager_is_connected()) {
        start_device_http_server();
    }

    xTaskCreate(sensor_monitor_task, "sensor_mon", 4096, NULL, 5, NULL);
    xTaskCreate(telemetry_broadcast_task, "telem_tx", 4096, NULL, 3, NULL);

    ESP_LOGI(TAG, "ResuePlu Narcotic Monitor System running.");
}
