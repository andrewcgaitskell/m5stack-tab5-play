// Sketch 03: Wi-Fi via the Tab5's ESP32-C6 co-processor, network time, and a
// test call to the home server's temperature API.
//
// The ESP32-P4 has no radio. esp_hosted talks to the C6 over SDIO and
// esp_wifi_remote exposes the normal esp_wifi_* API, so this is standard
// ESP-IDF Wi-Fi code. M5.begin() switches the C6 on (WLAN_PWR_EN on the
// 0x44 I/O expander).
#include <M5Unified.h>

#include <cstring>
#include <ctime>
#include <string>

#include <cJSON.h>
#include <esp_event.h>
#include <esp_http_client.h>
#include <esp_log.h>
#include <esp_netif.h>
#include <esp_netif_sntp.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <nvs_flash.h>

#if __has_include("secrets.h")
#include "secrets.h"
#else
#error "Missing common/secrets.h: copy common/secrets.example.h to common/secrets.h and fill it in."
#endif

static const char* TAG = "wifi_check";

namespace {

// Shared between the network task and the display loop.
struct Status {
    bool wifi_up = false;
    int retries = 0;
    int last_disconnect_reason = 0;
    char ip[16] = "";
    int rssi = 0;
    bool time_synced = false;
    int api_status = 0;      // HTTP status, or -1 for a connection error
    char api_error[48] = "";
    int api_bytes = 0;
    int api_sensors = -1;
    int api_ms = 0;
    int64_t api_checked_at = 0;  // esp_timer µs
} status;
SemaphoreHandle_t status_lock;

template <typename F>
void with_status(F f)
{
    xSemaphoreTake(status_lock, portMAX_DELAY);
    f(status);
    xSemaphoreGive(status_lock);
}

bool secrets_filled_in()
{
    return strcmp(WIFI_SSID, "your-wifi-name") != 0 && strlen(WIFI_SSID) > 0;
}

std::string api_url(const char* path)
{
    std::string base = API_BASE_URL;
    while (!base.empty() && base.back() == '/') base.pop_back();
    return base + path;
}

// ------------------------------------------------------------------ Wi-Fi

void on_wifi_event(void*, esp_event_base_t base, int32_t id, void* data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        auto* ev = static_cast<wifi_event_sta_disconnected_t*>(data);
        ESP_LOGW(TAG, "disconnected, reason %d; retrying", ev->reason);
        with_status([&](Status& s) {
            s.wifi_up = false;
            s.retries++;
            s.last_disconnect_reason = ev->reason;
            s.ip[0] = 0;
        });
        vTaskDelay(pdMS_TO_TICKS(2000));
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        auto* ev = static_cast<ip_event_got_ip_t*>(data);
        with_status([&](Status& s) {
            s.wifi_up = true;
            snprintf(s.ip, sizeof s.ip, IPSTR, IP2STR(&ev->ip_info.ip));
        });
        ESP_LOGI(TAG, "got IP " IPSTR, IP2STR(&ev->ip_info.ip));
    }
}

void wifi_start()
{
    esp_err_t err = nvs_flash_init();  // Wi-Fi keeps calibration data in NVS
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, nullptr));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi_event, nullptr));

    wifi_config_t cfg = {};
    strncpy((char*)cfg.sta.ssid, WIFI_SSID, sizeof cfg.sta.ssid);
    strncpy((char*)cfg.sta.password, WIFI_PASSWORD, sizeof cfg.sta.password);
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &cfg));
    ESP_ERROR_CHECK(esp_wifi_start());
}

// ------------------------------------------------------------------ API

void check_api()
{
    std::string url = api_url("/api/sensors");
    esp_http_client_config_t cfg = {};
    cfg.url = url.c_str();
    cfg.timeout_ms = 5000;  // API guide: ~5 s so a dead server can't stall us

    int64_t t0 = esp_timer_get_time();
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    int code = -1;
    std::string body;
    char err_text[48] = "";

    esp_err_t err = esp_http_client_open(client, 0);
    if (err == ESP_OK) {
        esp_http_client_fetch_headers(client);
        code = esp_http_client_get_status_code(client);
        char buf[1024];
        int n;
        while ((n = esp_http_client_read(client, buf, sizeof buf)) > 0) body.append(buf, n);
    } else {
        snprintf(err_text, sizeof err_text, "%s", esp_err_to_name(err));
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    int ms = (int)((esp_timer_get_time() - t0) / 1000);

    int sensors = -1;
    if (code == 200) {
        if (cJSON* root = cJSON_Parse(body.c_str())) {
            cJSON* list = cJSON_GetObjectItemCaseSensitive(root, "sensors");
            if (cJSON_IsArray(list)) sensors = cJSON_GetArraySize(list);
            cJSON_Delete(root);
        }
    }
    ESP_LOGI(TAG, "GET %s -> %d, %d bytes, %d sensors, %d ms %s", url.c_str(), code, (int)body.size(),
             sensors, ms, err_text);

    with_status([&](Status& s) {
        s.api_status = code;
        s.api_bytes = (int)body.size();
        s.api_sensors = sensors;
        s.api_ms = ms;
        s.api_checked_at = esp_timer_get_time();
        snprintf(s.api_error, sizeof s.api_error, "%s", err_text);
    });
}

void network_task(void*)
{
    wifi_start();

    bool sntp_started = false;
    int64_t next_api = 0;
    for (;;) {
        bool up = false;
        with_status([&](Status& s) { up = s.wifi_up; });

        if (up) {
            if (!sntp_started) {
                esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
                esp_netif_sntp_init(&sntp);
                sntp_started = true;
            }
            wifi_ap_record_t ap;
            if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
                with_status([&](Status& s) { s.rssi = ap.rssi; });
            }
            if (esp_timer_get_time() >= next_api) {
                check_api();
                next_api = esp_timer_get_time() + 30LL * 1000000;  // poll every 30 s
            }
        }
        bool synced = time(nullptr) > 1700000000;  // after 2023: clock has been set
        with_status([&](Status& s) { s.time_synced = synced; });
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

// ------------------------------------------------------------------ display

void line(int y, const char* label, const char* value, uint16_t colour)
{
    M5.Display.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
    M5.Display.drawString(label, 40, y);
    M5.Display.setTextColor(colour, TFT_BLACK);
    M5.Display.fillRect(300, y, 960, 40, TFT_BLACK);
    M5.Display.drawString(value, 300, y);
}

void draw(const Status& s)
{
    char buf[128];

    if (s.wifi_up) snprintf(buf, sizeof buf, "connected to %s", WIFI_SSID);
    else if (s.retries) snprintf(buf, sizeof buf, "retrying (%d), last reason %d", s.retries, s.last_disconnect_reason);
    else snprintf(buf, sizeof buf, "connecting to %s ...", WIFI_SSID);
    line(140, "Wi-Fi", buf, s.wifi_up ? TFT_GREEN : TFT_ORANGE);

    line(200, "IP address", s.wifi_up ? s.ip : "-", TFT_WHITE);

    if (s.wifi_up) snprintf(buf, sizeof buf, "%d dBm", s.rssi);
    line(260, "Signal", s.wifi_up ? buf : "-", TFT_WHITE);

    if (s.time_synced) {
        time_t now = time(nullptr);
        struct tm local;
        localtime_r(&now, &local);
        strftime(buf, sizeof buf, "%a %d %b %Y  %H:%M:%S %Z", &local);
    }
    line(320, "Time (UK)", s.time_synced ? buf : "waiting for network time", s.time_synced ? TFT_GREEN : TFT_ORANGE);

    if (s.api_checked_at == 0) {
        snprintf(buf, sizeof buf, "not checked yet");
    } else if (s.api_status == 200) {
        snprintf(buf, sizeof buf, "200 OK, %d sensors, %d bytes, %d ms", s.api_sensors, s.api_bytes, s.api_ms);
    } else if (s.api_status > 0) {
        snprintf(buf, sizeof buf, "HTTP %d", s.api_status);
    } else {
        snprintf(buf, sizeof buf, "failed: %s", s.api_error);
    }
    line(380, "API", buf, s.api_status == 200 ? TFT_GREEN : (s.api_checked_at ? TFT_RED : TFT_ORANGE));

    if (s.api_checked_at) {
        snprintf(buf, sizeof buf, "%d s ago", (int)((esp_timer_get_time() - s.api_checked_at) / 1000000));
        line(440, "Last check", buf, TFT_LIGHTGREY);
    }
}

}  // namespace

extern "C" void app_main(void)
{
    auto cfg = M5.config();
    M5.begin(cfg);
    M5.Display.setRotation(1);
    M5.Display.setBrightness(160);
    M5.Display.fillScreen(TFT_BLACK);
    M5.Display.setFont(&fonts::DejaVu24);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.drawString("Tab5 network check", 40, 40);
    M5.Display.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
    M5.Display.drawString(("API: " + api_url("/api/sensors")).c_str(), 40, 80);

    setenv("TZ", "GMT0BST,M3.5.0/1,M10.5.0", 1);
    tzset();

    if (!secrets_filled_in()) {
        M5.Display.setTextColor(TFT_RED, TFT_BLACK);
        M5.Display.drawString("Fill in WIFI_SSID / WIFI_PASSWORD in common/secrets.h, rebuild, reflash.", 40, 160);
        return;
    }

    status_lock = xSemaphoreCreateMutex();
    xTaskCreate(network_task, "network", 8192, nullptr, 5, nullptr);

    for (;;) {
        Status snapshot;
        with_status([&](Status& s) { snapshot = s; });
        draw(snapshot);
        M5.delay(1000);
    }
}
