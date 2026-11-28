#include "fake_api.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include <cJSON.h>
#include <esp_timer.h>

namespace {

constexpr int64_t BASE_NOW = 1795885000;  // late Nov 2026, matches real API data
constexpr int64_t DAY = 86400;

struct FakeSensor {
    const char* name;
    const char* source;
    const char* kind;   // "zigbee" or "shelly", for the history path
    float base;         // mean °C
    float swing;        // daily swing, °C
    float target;       // NAN = no setpoint
    bool has_data;      // false: last message had no temperature
    int64_t quiet_for;  // seconds since last reading
};

// Generic names, plus the one from the public API guide.
const FakeSensor SENSORS[] = {
    {"Fermenting House Thermometer", "Zigbee", "zigbee", 22.0f, 0.3f, 22.0f, true, 60},
    {"Kitchen", "Zigbee", "zigbee", 20.5f, 1.5f, NAN, true, 240},
    {"Living Room", "Zigbee", "zigbee", 21.0f, 1.2f, NAN, true, 600},
    {"Office", "Zigbee", "zigbee", 23.0f, 2.5f, NAN, true, 300},
    {"Outdoor H&T", "Zigbee", "zigbee", 8.0f, 3.0f, NAN, true, 2600},
    {"shelly_test_black", "Shelly", "shelly", 22.5f, 0.8f, NAN, true, 700},
    {"Spare Probe", "Zigbee", "zigbee", 0, 0, NAN, false, 1800},
};

std::string encode_path_segment(const char* s)
{
    std::string out;
    for (; *s; ++s) {
        if (*s == ' ') out += "%20";
        else out += *s;
    }
    return out;
}

std::string history_path(const FakeSensor& s)
{
    return std::string("/api/temperature/") + s.kind + "/" + encode_path_segment(s.name);
}

uint32_t hash(uint32_t a, uint32_t b)
{
    uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u + (a << 6) + (a >> 2));
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    return h;
}

float temperature_at(const FakeSensor& s, int idx, int64_t t, uint32_t k)
{
    float noise = ((hash(idx, k) % 1000) / 1000.0f - 0.5f) * 0.3f;
    if (!std::isnan(s.target)) {
        // Heater cycling around the setpoint every ~90 minutes.
        return s.target + 0.4f * sinf(2 * (float)M_PI * (t % 5400) / 5400.0f) + noise * 0.5f;
    }
    // Coolest around 05:00, warmest around 17:00 (UTC is close enough for the UK).
    float phase = 2 * (float)M_PI * ((t % DAY) - 5 * 3600) / (float)DAY;
    return s.base - s.swing * cosf(phase) + noise;
}

float round2(float v) { return roundf(v * 100) / 100; }

}  // namespace

int64_t fake_now()
{
    return BASE_NOW + esp_timer_get_time() / 1000000;
}

std::string fake_sensors_json()
{
    int64_t now = fake_now();
    cJSON* root = cJSON_CreateObject();
    cJSON* list = cJSON_AddArrayToObject(root, "sensors");

    for (int i = 0; i < (int)(sizeof(SENSORS) / sizeof(SENSORS[0])); ++i) {
        const FakeSensor& s = SENSORS[i];
        int64_t seen = now - s.quiet_for;
        cJSON* o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "name", s.name);
        cJSON_AddStringToObject(o, "source", s.source);
        if (s.has_data) cJSON_AddNumberToObject(o, "value", round2(temperature_at(s, i, seen, 0)));
        else cJSON_AddNullToObject(o, "value");
        if (std::isnan(s.target)) cJSON_AddNullToObject(o, "target");
        else cJSON_AddNumberToObject(o, "target", s.target);
        cJSON_AddNumberToObject(o, "seen", (double)seen);
        cJSON_AddStringToObject(o, "history", history_path(s).c_str());
        cJSON_AddItemToArray(list, o);
    }

    char* text = cJSON_PrintUnformatted(root);
    std::string json = text ? text : "{}";
    cJSON_free(text);
    cJSON_Delete(root);
    return json;
}

std::string fake_history_json(const std::string& path, int hours, int points)
{
    // Clamp exactly as the server does.
    hours = std::clamp(hours, 1, 720);
    points = std::clamp(points, 10, 1000);
    int64_t now = fake_now();
    int64_t t0 = now - (int64_t)hours * 3600;

    int idx = -1;
    for (int i = 0; i < (int)(sizeof(SENSORS) / sizeof(SENSORS[0])); ++i) {
        if (history_path(SENSORS[i]) == path) idx = i;
    }

    // Readings arrive on change, 4-40 minutes apart, like the real sensors.
    // Timestamps come from a fixed schedule so the curve is stable between polls.
    std::vector<std::pair<int64_t, float>> raw;
    if (idx >= 0 && SENSORS[idx].has_data) {
        const FakeSensor& s = SENSORS[idx];
        int64_t last = now - s.quiet_for;
        int64_t t = BASE_NOW - 31 * DAY;
        for (uint32_t k = 1; t <= last; ++k) {
            if (t >= t0) raw.push_back({t, round2(temperature_at(s, idx, t, k))});
            t += 265 + hash(idx + 100, k) % 2300;
        }
    }

    // Thin like the server: every n-th reading, always keeping the newest.
    std::vector<std::pair<int64_t, float>> kept;
    if ((int)raw.size() > points) {
        size_t step = (raw.size() + points - 1) / points;
        for (size_t i = 0; i < raw.size(); i += step) kept.push_back(raw[i]);
        if (kept.back() != raw.back()) kept.push_back(raw.back());
    } else {
        kept = raw;
    }

    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "name", idx >= 0 ? SENSORS[idx].name : "");
    cJSON_AddNumberToObject(root, "hours", hours);
    if (idx >= 0 && !std::isnan(SENSORS[idx].target)) cJSON_AddNumberToObject(root, "target", SENSORS[idx].target);
    else cJSON_AddNullToObject(root, "target");
    cJSON* arr = cJSON_AddArrayToObject(root, "points");
    for (auto& [t, c] : kept) {
        cJSON* p = cJSON_CreateArray();
        cJSON_AddItemToArray(p, cJSON_CreateNumber((double)t));
        cJSON_AddItemToArray(p, cJSON_CreateNumber(c));
        cJSON_AddItemToArray(arr, p);
    }
    if (kept.empty()) {
        cJSON_AddNullToObject(root, "latest");
    } else {
        cJSON* latest = cJSON_CreateArray();
        cJSON_AddItemToArray(latest, cJSON_CreateNumber((double)kept.back().first));
        cJSON_AddItemToArray(latest, cJSON_CreateNumber(kept.back().second));
        cJSON_AddItemToObject(root, "latest", latest);
    }

    char* text = cJSON_PrintUnformatted(root);
    std::string json = text ? text : "{}";
    cJSON_free(text);
    cJSON_Delete(root);
    return json;
}
