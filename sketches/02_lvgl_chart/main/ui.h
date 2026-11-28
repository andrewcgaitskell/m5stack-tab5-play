#pragma once

// Builds the screen and starts the 30 s refresh timer. Call after LVGL
// and its display/input drivers are set up.
void ui_init(const char* source_label);
