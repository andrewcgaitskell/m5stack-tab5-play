// Stand-in for the home server API: returns JSON strings in exactly the
// format of GET /api/sensors and GET <history>?hours=&points=, so the real
// parser and UI are exercised before any networking exists.
#pragma once

#include <cstdint>
#include <string>

int64_t fake_now();  // pretend wall clock, epoch seconds UTC
std::string fake_sensors_json();
std::string fake_history_json(const std::string& history_path, int hours, int points);
