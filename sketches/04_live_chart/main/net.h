// Networking for the live chart: Wi-Fi (via the ESP32-C6), SNTP, and the
// home server's temperature API. Runs in its own task; the LVGL thread
// polls for results with the net_take_* functions, so LVGL is only ever
// touched from one thread.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "api_model.h"

struct NetStatus {
    bool wifi_up = false;
    bool time_synced = false;
    int wifi_retries = 0;
};

struct SensorsUpdate {
    bool ok = false;
    std::vector<Sensor> sensors;
    std::string error;  // set when !ok
};

struct HistoryUpdate {
    bool ok = false;
    uint32_t request_id = 0;
    History history;
    std::string error;
};

// Starts Wi-Fi and the worker task, which fetches /api/sensors every 30 s.
void net_start();

// Ask for one sensor's history. Only the latest request is kept; the result
// comes back through net_take_history() tagged with request_id.
void net_request_history(uint32_t request_id, const std::string& path, int hours, int points);

// Non-blocking: return true and fill `out` if a new result is waiting.
bool net_take_sensors(SensorsUpdate& out);
bool net_take_history(HistoryUpdate& out);

NetStatus net_status();
