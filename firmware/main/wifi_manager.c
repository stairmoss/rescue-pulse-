#include "wifi_manager.h"

#include <stdio.h>
#include <string.h>
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "wifi_mgr";

#define NVS_NAMESPACE "resueplu_cfg"
#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1

static EventGroupHandle_t s_wifi_events = NULL;
static wifi_manager_config_t s_cfg = {0};
static char s_ip_str[32] = "0.0.0.0";
static bool s_connected = false;
static int s_retry_count = 0;
static int s_discovery_port = 5555;

static const char *SETUP_HTML =
    "<!DOCTYPE html><html><head><meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>ResuePlu WiFi Manager</title>"
    "<style>body{font-family:system-ui,sans-serif;background:#000;color:#ededed;padding:24px;max-width:420px;margin:auto}"
    "h1{font-size:20px;margin-bottom:4px}p{color:#888;font-size:13px;margin-bottom:20px}"
    "label{display:block;font-size:12px;color:#a1a1aa;margin:12px 0 4px}"
    "input{width:100%;box-sizing:border-box;padding:10px;border-radius:6px;border:1px solid #333;background:#111;color:#fff}"
    "button{margin-top:18px;width:100%;padding:11px;border:0;border-radius:6px;background:#fff;color:#000;font-weight:600;cursor:pointer}"
    "</style></head><body>"
    "<h1>ResuePlu Narcotic Monitor</h1>"
    "<p>Built-in WiFi Manager &amp; Telemetry Setup</p>"
    "<form method='POST' action='/save'>"
    "<label>WiFi SSID</label><input name='ssid' required placeholder='Your WiFi Network'>"
    "<label>WiFi Password</label><input name='password' type='password' placeholder='Password'>"
    "<label>Flask Server URL (optional - auto-discovered if blank)</label>"
    "<input name='server_url' placeholder='http://192.168.1.100:5000'>"
    "<label>Emergency SMS Number (SIM800L)</label>"
    "<input name='phone' placeholder='+15551234567'>"
    "<button type='submit'>Save &amp; Connect</button></form></body></html>";

static void load_nvs_config(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) == ESP_OK) {
        size_t len = sizeof(s_cfg.ssid);
        nvs_get_str(h, "ssid", s_cfg.ssid, &len);
        len = sizeof(s_cfg.password);
        nvs_get_str(h, "password", s_cfg.password, &len);
        len = sizeof(s_cfg.server_url);
        nvs_get_str(h, "server_url", s_cfg.server_url, &len);
        len = sizeof(s_cfg.emergency_phone);
        nvs_get_str(h, "phone", s_cfg.emergency_phone, &len);
        nvs_close(h);
    }
}

esp_err_t wifi_manager_save_config(const wifi_manager_config_t *cfg)
{
    if (!cfg) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    nvs_set_str(h, "ssid", cfg->ssid);
    nvs_set_str(h, "password", cfg->password);
    nvs_set_str(h, "server_url", cfg->server_url);
    nvs_set_str(h, "phone", cfg->emergency_phone);
    err = nvs_commit(h);
    nvs_close(h);
    s_cfg = *cfg;
    return err;
}

static void url_decode(char *dst, const char *src, size_t max_len)
{
    size_t i = 0;
    while (*src && i + 1 < max_len) {
        if (*src == '+') {
            dst[i++] = ' ';
            src++;
        } else if (*src == '%' && src[1] && src[2]) {
            char hex[3] = {src[1], src[2], 0};
            dst[i++] = (char)strtol(hex, NULL, 16);
            src += 3;
        } else {
            dst[i++] = *src++;
        }
    }
    dst[i] = '\0';
}

static void extract_form_field(const char *body, const char *key, char *out, size_t max_len)
{
    out[0] = '\0';
    size_t key_len = strlen(key);
    const char *p = body;
    while ((p = strstr(p, key)) != NULL) {
        if ((p == body || *(p - 1) == '&') && p[key_len] == '=') {
            const char *val = p + key_len + 1;
            const char *end = strchr(val, '&');
            size_t raw_len = end ? (size_t)(end - val) : strlen(val);
            char raw[256] = {0};
            if (raw_len >= sizeof(raw)) raw_len = sizeof(raw) - 1;
            memcpy(raw, val, raw_len);
            url_decode(out, raw, max_len);
            return;
        }
        p += key_len;
    }
}

static esp_err_t portal_get_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    httpd_resp_send(req, SETUP_HTML, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t portal_post_handler(httpd_req_t *req)
{
    char body[512] = {0};
    int len = httpd_req_recv(req, body, sizeof(body) - 1);
    if (len <= 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Empty body");
        return ESP_FAIL;
    }

    wifi_manager_config_t next = s_cfg;
    extract_form_field(body, "ssid", next.ssid, sizeof(next.ssid));
    extract_form_field(body, "password", next.password, sizeof(next.password));
    extract_form_field(body, "server_url", next.server_url, sizeof(next.server_url));
    extract_form_field(body, "phone", next.emergency_phone, sizeof(next.emergency_phone));

    wifi_manager_save_config(&next);
    httpd_resp_set_type(req, "text/html");
    httpd_resp_sendstr(req, "<html><body style='background:#000;color:#fff;font-family:sans-serif;padding:24px'>"
                            "<h2>Saved! Rebooting ESP32...</h2></body></html>");
    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_restart();
    return ESP_OK;
}

static void start_captive_portal_server(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    httpd_handle_t server = NULL;
    if (httpd_start(&server, &config) == ESP_OK) {
        httpd_uri_t root = {.uri = "/", .method = HTTP_GET, .handler = portal_get_handler};
        httpd_uri_t save = {.uri = "/save", .method = HTTP_POST, .handler = portal_post_handler};
        httpd_register_uri_handler(server, &root);
        httpd_register_uri_handler(server, &save);
        ESP_LOGI(TAG, "Captive portal active at http://192.168.4.1");
    }
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_connected = false;
        if (s_retry_count < 8) {
            s_retry_count++;
            esp_wifi_connect();
        } else if (s_wifi_events) {
            xEventGroupSetBits(s_wifi_events, WIFI_FAIL_BIT);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)data;
        snprintf(s_ip_str, sizeof(s_ip_str), IPSTR, IP2STR(&event->ip_info.ip));
        s_connected = true;
        s_retry_count = 0;
        ESP_LOGI(TAG, "Connected to WiFi! ESP32 IP: %s", s_ip_str);
        if (s_wifi_events) {
            xEventGroupSetBits(s_wifi_events, WIFI_CONNECTED_BIT);
        }
    }
}

static void udp_discovery_task(void *arg)
{
    (void)arg;
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    if (sock < 0) {
        vTaskDelete(NULL);
        return;
    }

    int reuse = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    struct sockaddr_in bind_addr = {
        .sin_family = AF_INET,
        .sin_port = htons(s_discovery_port),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (bind(sock, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) < 0) {
        close(sock);
        vTaskDelete(NULL);
        return;
    }

    char rx[128];
    while (1) {
        struct sockaddr_in src_addr;
        socklen_t addr_len = sizeof(src_addr);
        int len = recvfrom(sock, rx, sizeof(rx) - 1, 0, (struct sockaddr *)&src_addr, &addr_len);
        if (len > 0) {
            rx[len] = '\0';
            if (strstr(rx, "RESUEPLU_DISCOVER") != NULL) {
                char reply[256];
                snprintf(reply, sizeof(reply),
                         "{\"device\":\"resueplu-esp32\",\"ip\":\"%s\",\"port\":80,\"connected\":%s}",
                         s_ip_str, s_connected ? "true" : "false");
                sendto(sock, reply, strlen(reply), 0, (struct sockaddr *)&src_addr, addr_len);
            }
        }
    }
}

esp_err_t wifi_manager_start(const char *ap_ssid, int discovery_port)
{
    s_discovery_port = discovery_port > 0 ? discovery_port : 5555;
    s_wifi_events = xEventGroupCreate();

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init_cfg));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));

    load_nvs_config();

    if (strlen(s_cfg.ssid) > 0) {
        wifi_config_t sta_cfg = {0};
        snprintf((char *)sta_cfg.sta.ssid, sizeof(sta_cfg.sta.ssid), "%s", s_cfg.ssid);
        snprintf((char *)sta_cfg.sta.password, sizeof(sta_cfg.sta.password), "%s", s_cfg.password);
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_cfg));
        ESP_ERROR_CHECK(esp_wifi_start());

        EventBits_t bits = xEventGroupWaitBits(s_wifi_events, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
                                               pdFALSE, pdFALSE, pdMS_TO_TICKS(15000));
        if (bits & WIFI_CONNECTED_BIT) {
            xTaskCreate(udp_discovery_task, "udp_disc", 3072, NULL, 4, NULL);
            return ESP_OK;
        }
        ESP_LOGW(TAG, "STA connection failed, falling back to SoftAP WiFi Manager");
    }

    wifi_config_t ap_cfg = {
        .ap = {
            .channel = 1,
            .max_connection = 4,
            .authmode = WIFI_AUTH_OPEN,
        },
    };
    snprintf((char *)ap_cfg.ap.ssid, sizeof(ap_cfg.ap.ssid), "%s",
             (ap_ssid && strlen(ap_ssid) > 0) ? ap_ssid : "ResuePlu-Setup");
    ap_cfg.ap.ssid_len = strlen((char *)ap_cfg.ap.ssid);

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());

    snprintf(s_ip_str, sizeof(s_ip_str), "192.168.4.1");
    start_captive_portal_server();
    xTaskCreate(udp_discovery_task, "udp_disc", 3072, NULL, 4, NULL);
    return ESP_OK;
}

bool wifi_manager_is_connected(void)
{
    return s_connected;
}

void wifi_manager_get_ip(char *out_ip, size_t max_len)
{
    snprintf(out_ip, max_len, "%s", s_ip_str);
}

void wifi_manager_get_config(wifi_manager_config_t *out_cfg)
{
    if (out_cfg) {
        *out_cfg = s_cfg;
    }
}
