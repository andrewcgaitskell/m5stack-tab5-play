#include "net.h"

#include <cstring>
#include <ctime>
#include <optional>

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
#include <lwip/netdb.h>
#include <nvs_flash.h>

#include "secrets.h"

static const char* TAG = "net";

namespace {

constexpr int64_t POLL_US = 30LL * 1000000;  // API guide: poll every 30-60 s
constexpr int HTTP_TIMEOUT_MS = 5000;        // API guide: ~5 s
constexpr size_t MAX_BODY = 256 * 1024;      // 1000 points is ~25 KB; refuse anything silly

SemaphoreHandle_t lock;
TaskHandle_t worker;

// Everything below is guarded by `lock`.
NetStatus status;
std::optional<SensorsUpdate> sensors_result;
std::optional<HistoryUpdate> history_result;
struct HistoryRequest {
    uint32_t id;
    std::string path;
    int hours;
    int points;
};
std::optional<HistoryRequest> history_request;

template <typename F>
auto locked(F f)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    auto result = f();
    xSemaphoreGive(lock);
    return result;
}

// ------------------------------------------------------------------ base URL

// API_BASE_URL split into parts, with the host's IP cached after the first
// lookup: resolving "x.local" costs ~1 s of multicast every time.
struct Base {
    std::string host;
    int port = 80;
    std::string ip;  // empty until resolved
} base;

void parse_base_url()
{
    std::string url = API_BASE_URL;
    if (url.rfind("http://", 0) == 0) url = url.substr(7);
    size_t slash = url.find('/');
    if (slash != std::string::npos) url = url.substr(0, slash);
    size_t colon = url.find(':');
    base.host = url.substr(0, colon);
    if (colon != std::string::npos) base.port = atoi(url.c_str() + colon + 1);
}

bool resolve_host()
{
    if (!base.ip.empty()) return true;
    addrinfo hints = {};
    hints.ai_family = AF_INET;
    addrinfo* res = nullptr;
    if (getaddrinfo(base.host.c_str(), nullptr, &hints, &res) != 0 || !res) return false;
    char buf[16];
    inet_ntoa_r(((sockaddr_in*)res->ai_addr)->sin_addr, buf, sizeof buf);
    freeaddrinfo(res);
    base.ip = buf;
    ESP_LOGI(TAG, "%s resolved to %s", base.host.c_str(), buf);
    return true;
}

// GET base + path. Returns the HTTP status, or -1 with `error` set.
int http_get(const std::string& path, std::string& body, std::string& error)
{
    if (!resolve_host()) {
        error = "can't resolve " + base.host;
        return -1;
    }
    std::string url = "http://" + base.ip + ":" + std::to_string(base.port) + path;

    esp_http_client_config_t cfg = {};
    cfg.url = url.c_str();
    cfg.timeout_ms = HTTP_TIMEOUT_MS;
    esp_http_client_handle_t client = esp_http_client_init(&cfg);

    int code = -1;
    esp_err_t err = esp_http_client_open(client, 0);
    if (err == ESP_OK) {
        esp_http_client_fetch_headers(client);
        code = esp_http_client_get_status_code(client);
        char buf[2048];
        int n;
        while ((n = esp_http_client_read(client, buf, sizeof buf)) > 0) {
            if (body.size() + n > MAX_BODY) {
                error = "response too large";
                code = -1;
                break;
            }
            body.append(buf, n);
        }
        if (n < 0 && code > 0) {
            error = "read failed";
            code = -1;
        }
    } else {
        error = esp_err_to_name(err);
        base.ip.clear();  // the Pi may have a new address; look it up again next time
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);

    if (code > 0 && code != 200) error = "HTTP " + std::to_string(code);
    return code;
}

// ------------------------------------------------------------------ fetches

void fetch_sensors()
{
    SensorsUpdate u;
    std::string body;
    if (http_get("/api/sensors", body, u.error) == 200) {
        u.ok = parse_sensors(body.c_str(), u.sensors);
        if (!u.ok) u.error = "bad JSON";
    }
    ESP_LOGI(TAG, "sensors: %s (%d)", u.ok ? "ok" : u.error.c_str(), (int)u.sensors.size());
    locked([&] { sensors_result = std::move(u); return 0; });
}

void fetch_history(const HistoryRequest& req)
{
    HistoryUpdate u;
    u.request_id = req.id;
    std::string body;
    // `path` comes from /api/sensors already URL-encoded; just add the query.
    std::string path = req.path + "?hours=" + std::to_string(req.hours) + "&points=" + std::to_string(req.points);
    int64_t t0 = esp_timer_get_time();
    if (http_get(path, body, u.error) == 200) {
        u.ok = parse_history(body.c_str(), u.history);
        if (!u.ok) u.error = "bad JSON";
    }
    ESP_LOGI(TAG, "history %s: %s, %d points, %d bytes, %d ms", req.path.c_str(),
             u.ok ? "ok" : u.error.c_str(), (int)u.history.points.size(), (int)body.size(),
             (int)((esp_timer_get_time() - t0) / 1000));
    locked([&] { history_result = std::move(u); return 0; });
}

// ------------------------------------------------------------------ Wi-Fi

void on_event(void*, esp_event_base_t event_base, int32_t id, void* data)
{
    if (event_base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (event_base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        auto* ev = static_cast<wifi_event_sta_disconnected_t*>(data);
        ESP_LOGW(TAG, "Wi-Fi disconnected (reason %d), retrying", ev->reason);
        locked([] { status.wifi_up = false; status.wifi_retries++; return 0; });
        vTaskDelay(pdMS_TO_TICKS(2000));
        esp_wifi_connect();
    } else if (event_base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        auto* ev = static_cast<ip_event_got_ip_t*>(data);
        ESP_LOGI(TAG, "got IP " IPSTR, IP2STR(&ev->ip_info.ip));
        locked([] { status.wifi_up = true; return 0; });
        xTaskNotifyGive(worker);  // fetch straight away
    }
}

void wifi_start()
{
    esp_err_t err = nvs_flash_init();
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
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, nullptr));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, nullptr));

    wifi_config_t cfg = {};
    strncpy((char*)cfg.sta.ssid, WIFI_SSID, sizeof cfg.sta.ssid);
    strncpy((char*)cfg.sta.password, WIFI_PASSWORD, sizeof cfg.sta.password);
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &cfg));
    ESP_ERROR_CHECK(esp_wifi_start());

    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    esp_netif_sntp_init(&sntp);  // syncs once Wi-Fi is up
}

// ------------------------------------------------------------------ worker

void worker_task(void*)
{
    wifi_start();

    int64_t next_sensors = 0;
    int64_t time_wait_until = 0;
    for (;;) {
        // Woken by a history request, by getting an IP, or by the poll timeout.
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));

        bool synced = time(nullptr) > 1700000000;
        bool up = locked([&] { status.time_synced = synced; return status.wifi_up; });
        if (!up) continue;

        // Give SNTP up to 15 s so the first screen can show real ages.
        if (time_wait_until == 0) time_wait_until = esp_timer_get_time() + 15LL * 1000000;
        if (!synced && esp_timer_get_time() < time_wait_until) continue;

        auto req = locked([] {
            auto r = history_request;
            history_request.reset();
            return r;
        });
        if (req) fetch_history(*req);

        if (esp_timer_get_time() >= next_sensors) {
            fetch_sensors();
            next_sensors = esp_timer_get_time() + POLL_US;
        }
    }
}

}  // namespace

void net_start()
{
    lock = xSemaphoreCreateMutex();
    parse_base_url();
    xTaskCreate(worker_task, "net", 12288, nullptr, 5, &worker);
}

void net_request_history(uint32_t request_id, const std::string& path, int hours, int points)
{
    locked([&] { history_request = HistoryRequest{request_id, path, hours, points}; return 0; });
    if (worker) xTaskNotifyGive(worker);
}

bool net_take_sensors(SensorsUpdate& out)
{
    return locked([&] {
        if (!sensors_result) return false;
        out = std::move(*sensors_result);
        sensors_result.reset();
        return true;
    });
}

bool net_take_history(HistoryUpdate& out)
{
    return locked([&] {
        if (!history_result) return false;
        out = std::move(*history_result);
        history_result.reset();
        return true;
    });
}

NetStatus net_status()
{
    return locked([] { return status; });
}
