#pragma once

// Builds the screen and starts a 200 ms LVGL timer that picks up network
// results. Call after LVGL and its drivers are set up and net_start().
void ui_init();
