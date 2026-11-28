// Data model and JSON parsing for the home server's temperature API.
// Contract: https://github.com/andrewcgaitskell/m5stack-tab5-play/issues/1
// Kept free of LVGL and networking so later sketches can reuse it as-is.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct Sensor {
    std::string name;
    std::string source;   // "Zigbee" or "Shelly"
    std::string history;  // path, already URL-encoded
    bool has_value = false;
    float value = 0;      // °C
    bool has_target = false;
    float target = 0;     // °C setpoint
    int64_t seen = 0;     // epoch seconds UTC
};

struct Reading {
    int64_t t;  // epoch seconds UTC
    float c;    // °C
};

struct History {
    std::string name;
    int hours = 0;
    bool has_target = false;
    float target = 0;
    std::vector<Reading> points;  // oldest first, unevenly spaced
};

// Both return false on malformed JSON; callers keep their last good data.
bool parse_sensors(const char* json, std::vector<Sensor>& out);
bool parse_history(const char* json, History& out);
