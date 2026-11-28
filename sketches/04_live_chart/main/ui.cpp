// Live temperature overview + history chart for the Tab5's 1280x720 screen.
// Same layout as sketch 02; data now comes from net.cpp. All LVGL calls
// happen here, on the LVGL thread.
#include "ui.h"

#include <cmath>
#include <cstdio>
#include <ctime>
#include <string>
#include <vector>

#include <esp_timer.h>
#include <lvgl.h>

#include "api_model.h"
#include "net.h"

namespace {

constexpr int TOP_H = 60;
constexpr int LIST_W = 420;
constexpr int CHART_X = 500, CHART_Y = 190, CHART_W = 750, CHART_H = 440;
constexpr int Y_TICKS = 5;
constexpr int X_TICKS = 6;

constexpr int RANGE_HOURS[] = {6, 24, 168, 720};
constexpr const char* RANGE_TEXT[] = {"6 h", "24 h", "7 d", "30 d"};
constexpr int N_RANGES = sizeof(RANGE_HOURS) / sizeof(RANGE_HOURS[0]);

constexpr int64_t STALE_AFTER_S = 90;  // > 2 missed polls

const lv_color_t LINE_COLOR = lv_color_hex(0xFF7A5C);
const lv_color_t TARGET_COLOR = lv_color_hex(0x7CC4FF);
const lv_color_t MUTED = lv_color_hex(0x98A39D);
const lv_color_t WARN = lv_color_hex(0xFFB347);

struct {
    std::vector<Sensor> sensors;
    int selected = 0;
    int range = 1;

    uint32_t history_request = 0;  // id of the request we're waiting for / showing
    int64_t last_ok_uptime = 0;    // esp_timer µs of the last good /api/sensors
    time_t last_ok_wall = 0;
    std::string last_error;
    std::string status_text;

    lv_obj_t* status;
    lv_obj_t* list;
    lv_obj_t* title;
    lv_obj_t* value;
    lv_obj_t* detail;
    lv_obj_t* chart;
    lv_chart_series_t* series;
    lv_obj_t* overlay;  // "Loading...", "No data...", errors
    lv_obj_t* target_line;
    lv_obj_t* target_text;
    lv_obj_t* y_labels[Y_TICKS];
    lv_obj_t* x_labels[X_TICKS];
    lv_obj_t* range_buttons[N_RANGES];
    lv_point_precise_t target_points[2];
} ui;

// Wall clock once SNTP has synced; until then, the newest reading's time.
int64_t now()
{
    if (net_status().time_synced) return time(nullptr);
    int64_t latest = 0;
    for (const Sensor& s : ui.sensors) latest = s.seen > latest ? s.seen : latest;
    return latest;
}

std::string format_age(int64_t seen)
{
    int64_t age = now() - seen;
    char buf[32];
    if (age < 90) return "just now";
    if (age < 90 * 60) snprintf(buf, sizeof buf, "%d min ago", (int)(age / 60));
    else snprintf(buf, sizeof buf, "%d h ago", (int)(age / 3600));
    return buf;
}

std::string format_time(int64_t t, const char* fmt)
{
    time_t tt = (time_t)t;
    struct tm local;
    localtime_r(&tt, &local);
    char buf[32];
    strftime(buf, sizeof buf, fmt, &local);
    return buf;
}

void show_overlay(const char* text)
{
    lv_label_set_text(ui.overlay, text);
    lv_obj_align_to(ui.overlay, ui.chart, LV_ALIGN_CENTER, 0, 0);
    lv_obj_remove_flag(ui.overlay, LV_OBJ_FLAG_HIDDEN);
}

void request_history();
void select_sensor(int index);

// ------------------------------------------------------------------ list

void on_sensor_clicked(lv_event_t* e)
{
    select_sensor((int)(intptr_t)lv_event_get_user_data(e));
}

std::string tile_detail(const Sensor& s)
{
    std::string detail = s.source + "  " LV_SYMBOL_BULLET "  " + format_age(s.seen);
    if (s.has_target) {
        char buf[32];
        snprintf(buf, sizeof buf, "  " LV_SYMBOL_BULLET "  target %.1f°", s.target);
        detail += buf;
    }
    return detail;
}

// Tile children: 0 = name, 1 = value, 2 = detail.
void fill_tile(lv_obj_t* tile, const Sensor& s)
{
    lv_label_set_text(lv_obj_get_child(tile, 0), s.name.c_str());
    lv_obj_t* value = lv_obj_get_child(tile, 1);
    if (s.has_value) lv_label_set_text_fmt(value, "%.1f°", s.value);
    else lv_label_set_text(value, "--");
    lv_label_set_text(lv_obj_get_child(tile, 2), tile_detail(s).c_str());
}

void build_tile(int i)
{
    lv_obj_t* tile = lv_button_create(ui.list);
    lv_obj_set_size(tile, lv_pct(100), 84);
    lv_obj_add_flag(tile, LV_OBJ_FLAG_CHECKABLE);
    lv_obj_set_style_radius(tile, 10, 0);
    lv_obj_add_event_cb(tile, on_sensor_clicked, LV_EVENT_CLICKED, (void*)(intptr_t)i);
    if (i == ui.selected) lv_obj_add_state(tile, LV_STATE_CHECKED);

    lv_obj_t* name = lv_label_create(tile);
    lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_size(name, 270, lv_font_get_line_height(&lv_font_montserrat_20));
    lv_obj_align(name, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t* value = lv_label_create(tile);
    lv_obj_set_style_text_font(value, &lv_font_montserrat_28, 0);
    lv_obj_align(value, LV_ALIGN_RIGHT_MID, 0, 0);

    lv_obj_t* sub = lv_label_create(tile);
    lv_obj_set_style_text_font(sub, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_opa(sub, LV_OPA_80, 0);
    lv_obj_align(sub, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    fill_tile(tile, ui.sensors[i]);
}

// Update tiles in place when the sensor list is unchanged, so the list
// doesn't jump back to the top every 30 s; rebuild only when it changes.
void apply_sensors(std::vector<Sensor>&& fresh)
{
    std::string current = ui.sensors.empty() ? "" : ui.sensors[ui.selected].name;
    bool same = fresh.size() == ui.sensors.size();
    for (size_t i = 0; same && i < fresh.size(); ++i) same = fresh[i].name == ui.sensors[i].name;

    ui.sensors = std::move(fresh);
    if (same) {
        for (int i = 0; i < (int)ui.sensors.size(); ++i) fill_tile(lv_obj_get_child(ui.list, i), ui.sensors[i]);
        return;
    }

    ui.selected = 0;
    for (int i = 0; i < (int)ui.sensors.size(); ++i) {
        if (ui.sensors[i].name == current) ui.selected = i;
    }
    lv_obj_clean(ui.list);
    for (int i = 0; i < (int)ui.sensors.size(); ++i) build_tile(i);
}

void select_sensor(int index)
{
    if (index < 0 || index >= (int)ui.sensors.size()) return;
    ui.selected = index;
    for (int i = 0; i < (int)lv_obj_get_child_count(ui.list); ++i) {
        lv_obj_t* tile = lv_obj_get_child(ui.list, i);
        if (i == index) lv_obj_add_state(tile, LV_STATE_CHECKED);
        else lv_obj_remove_state(tile, LV_STATE_CHECKED);
    }
    show_overlay("Loading...");
    request_history();
}

// ------------------------------------------------------------------ chart

void on_range_clicked(lv_event_t* e)
{
    ui.range = (int)(intptr_t)lv_event_get_user_data(e);
    for (int i = 0; i < N_RANGES; ++i) {
        if (i == ui.range) lv_obj_add_state(ui.range_buttons[i], LV_STATE_CHECKED);
        else lv_obj_remove_state(ui.range_buttons[i], LV_STATE_CHECKED);
    }
    show_overlay("Loading...");
    request_history();
}

void update_header()
{
    if (ui.sensors.empty()) return;
    const Sensor& s = ui.sensors[ui.selected];
    lv_label_set_text(ui.title, s.name.c_str());
    if (s.has_value) lv_label_set_text_fmt(ui.value, "%.1f°C", s.value);
    else lv_label_set_text(ui.value, "--");
    lv_label_set_text_fmt(ui.detail, "%s  " LV_SYMBOL_BULLET "  updated %s", s.source.c_str(),
                          format_age(s.seen).c_str());
}

void request_history()
{
    if (ui.sensors.empty()) return;
    update_header();
    // points ~ chart width in pixels, as the API guide suggests.
    net_request_history(++ui.history_request, ui.sensors[ui.selected].history, RANGE_HOURS[ui.range], CHART_W);
}

void clear_chart()
{
    lv_chart_set_point_count(ui.chart, 1);
    lv_chart_set_all_values(ui.chart, ui.series, LV_CHART_POINT_NONE);
    for (auto* l : ui.y_labels) lv_label_set_text(l, "");
    for (auto* l : ui.x_labels) lv_label_set_text(l, "");
    lv_obj_add_flag(ui.target_line, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(ui.target_text, LV_OBJ_FLAG_HIDDEN);
}

void draw_history(const History& h)
{
    int64_t t1 = now();
    int64_t t0 = t1 - (int64_t)h.hours * 3600;

    if (h.points.empty()) {
        clear_chart();
        char buf[48];
        snprintf(buf, sizeof buf, "No data in last %s", RANGE_TEXT[ui.range]);
        show_overlay(buf);
        return;
    }
    lv_obj_add_flag(ui.overlay, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(ui.target_line, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(ui.target_text, LV_OBJ_FLAG_HIDDEN);

    float lo = h.points[0].c, hi = lo;
    for (const Reading& r : h.points) {
        lo = fminf(lo, r.c);
        hi = fmaxf(hi, r.c);
    }
    if (h.has_target) {
        lo = fminf(lo, h.target);
        hi = fmaxf(hi, h.target);
    }
    lo = floorf((lo - 0.3f) * 2) / 2;
    hi = ceilf((hi + 0.3f) * 2) / 2;

    // Plot against real time (readings are unevenly spaced): x = seconds since window start.
    lv_chart_set_axis_range(ui.chart, LV_CHART_AXIS_PRIMARY_X, 0, (int32_t)(t1 - t0));
    lv_chart_set_axis_range(ui.chart, LV_CHART_AXIS_PRIMARY_Y, (int32_t)lroundf(lo * 100), (int32_t)lroundf(hi * 100));
    lv_chart_set_point_count(ui.chart, h.points.size());
    lv_chart_set_x_start_point(ui.chart, ui.series, 0);
    for (size_t i = 0; i < h.points.size(); ++i) {
        int64_t x = h.points[i].t - t0;
        if (x < 0) x = 0;  // clock skew between Pi and Tab5
        lv_chart_set_series_value_by_id2(ui.chart, ui.series, i, (int32_t)x, (int32_t)lroundf(h.points[i].c * 100));
    }
    lv_chart_refresh(ui.chart);

    for (int k = 0; k < Y_TICKS; ++k) {
        lv_label_set_text_fmt(ui.y_labels[k], "%.1f°", hi - k * (hi - lo) / (Y_TICKS - 1));
    }
    const char* fmt = (t1 - t0) <= 24 * 3600 ? "%H:%M" : (t1 - t0) <= 7 * 86400 ? "%a %H:%M" : "%d %b";
    for (int k = 0; k < X_TICKS; ++k) {
        lv_label_set_text(ui.x_labels[k], format_time(t0 + k * (t1 - t0) / (X_TICKS - 1), fmt).c_str());
    }

    if (h.has_target) {
        int y = CHART_Y + (int)lroundf((hi - h.target) / (hi - lo) * CHART_H);
        lv_obj_set_pos(ui.target_line, CHART_X, y);
        lv_obj_remove_flag(ui.target_line, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text_fmt(ui.target_text, "target %.1f°", h.target);
        lv_obj_align_to(ui.target_text, ui.target_line, LV_ALIGN_OUT_TOP_RIGHT, 0, -2);
        lv_obj_remove_flag(ui.target_text, LV_OBJ_FLAG_HIDDEN);
    }
}

// ------------------------------------------------------------------ polling

void update_status()
{
    NetStatus ns = net_status();
    char buf[160];
    lv_color_t colour = MUTED;

    if (!ns.wifi_up) {
        if (ns.wifi_retries) snprintf(buf, sizeof buf, LV_SYMBOL_WIFI "  reconnecting (try %d)", ns.wifi_retries);
        else snprintf(buf, sizeof buf, LV_SYMBOL_WIFI "  connecting...");
        colour = WARN;
    } else if (ui.last_ok_uptime == 0) {
        if (ui.last_error.empty()) snprintf(buf, sizeof buf, "loading...");
        else snprintf(buf, sizeof buf, LV_SYMBOL_WARNING "  server unavailable: %s", ui.last_error.c_str());
        colour = ui.last_error.empty() ? MUTED : WARN;
    } else {
        int64_t age_s = (esp_timer_get_time() - ui.last_ok_uptime) / 1000000;
        std::string at = ns.time_synced ? format_time(ui.last_ok_wall, "%H:%M:%S") : "";
        if (age_s > STALE_AFTER_S) {
            snprintf(buf, sizeof buf, LV_SYMBOL_WARNING "  stale: last update %s (%s)", at.c_str(),
                     ui.last_error.empty() ? "no reply" : ui.last_error.c_str());
            colour = WARN;
        } else {
            snprintf(buf, sizeof buf, "Updated %s", at.c_str());
        }
    }

    if (ui.status_text != buf) {  // avoid redrawing every 200 ms
        ui.status_text = buf;
        lv_label_set_text(ui.status, buf);
        lv_obj_set_style_text_color(ui.status, colour, 0);
        lv_obj_align(ui.status, LV_ALIGN_TOP_RIGHT, -20, 22);
    }
}

void on_poll_timer(lv_timer_t*)
{
    SensorsUpdate su;
    if (net_take_sensors(su)) {
        if (su.ok) {
            bool first = ui.sensors.empty();
            ui.last_error.clear();
            ui.last_ok_uptime = esp_timer_get_time();
            ui.last_ok_wall = time(nullptr);
            apply_sensors(std::move(su.sensors));
            if (ui.sensors.empty()) {
                clear_chart();
                show_overlay("No sensor has reported in the last 24 h");
            } else {
                if (first) show_overlay("Loading...");
                request_history();  // pick up new readings on the chart too
            }
        } else {
            ui.last_error = su.error;  // keep showing the last good data
        }
    }

    HistoryUpdate hu;
    if (net_take_history(hu) && hu.request_id == ui.history_request) {
        if (hu.ok) draw_history(hu.history);
        else if (lv_chart_get_point_count(ui.chart) <= 1) show_overlay(("Couldn't load history: " + hu.error).c_str());
    }

    update_status();
}

// ------------------------------------------------------------------ build

void build(lv_obj_t* scr)
{
    lv_obj_t* title = lv_label_create(scr);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_28, 0);
    lv_label_set_text(title, "Temperatures");
    lv_obj_set_pos(title, 20, 14);

    ui.status = lv_label_create(scr);
    lv_obj_set_style_text_font(ui.status, &lv_font_montserrat_16, 0);

    ui.list = lv_obj_create(scr);
    lv_obj_set_pos(ui.list, 10, TOP_H);
    lv_obj_set_size(ui.list, LIST_W, 720 - TOP_H - 10);
    lv_obj_set_flex_flow(ui.list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(ui.list, 8, 0);
    lv_obj_set_style_pad_row(ui.list, 8, 0);
    lv_obj_set_style_bg_opa(ui.list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(ui.list, 0, 0);

    ui.title = lv_label_create(scr);
    lv_obj_set_pos(ui.title, CHART_X - 50, TOP_H + 6);
    lv_obj_set_width(ui.title, 460);
    lv_label_set_long_mode(ui.title, LV_LABEL_LONG_MODE_DOTS);
    lv_label_set_text(ui.title, "");

    ui.value = lv_label_create(scr);
    lv_obj_set_style_text_font(ui.value, &lv_font_montserrat_40, 0);
    lv_obj_set_pos(ui.value, CHART_X - 50, TOP_H + 34);
    lv_label_set_text(ui.value, "");

    ui.detail = lv_label_create(scr);
    lv_obj_set_style_text_font(ui.detail, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(ui.detail, MUTED, 0);
    lv_obj_set_pos(ui.detail, CHART_X + 140, TOP_H + 50);
    lv_label_set_text(ui.detail, "");

    for (int i = 0; i < N_RANGES; ++i) {
        lv_obj_t* b = lv_button_create(scr);
        lv_obj_set_size(b, 80, 48);
        lv_obj_set_pos(b, CHART_X + CHART_W - (N_RANGES - i) * 88 + 8, TOP_H + 10);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CHECKABLE);
        if (i == ui.range) lv_obj_add_state(b, LV_STATE_CHECKED);
        lv_obj_add_event_cb(b, on_range_clicked, LV_EVENT_CLICKED, (void*)(intptr_t)i);
        lv_obj_t* l = lv_label_create(b);
        lv_label_set_text(l, RANGE_TEXT[i]);
        lv_obj_center(l);
        ui.range_buttons[i] = b;
    }

    ui.chart = lv_chart_create(scr);
    lv_obj_set_pos(ui.chart, CHART_X, CHART_Y);
    lv_obj_set_size(ui.chart, CHART_W, CHART_H);
    lv_chart_set_type(ui.chart, LV_CHART_TYPE_SCATTER);
    lv_chart_set_div_line_count(ui.chart, Y_TICKS, X_TICKS);
    lv_obj_set_style_pad_all(ui.chart, 0, 0);
    lv_obj_set_style_radius(ui.chart, 0, 0);
    lv_obj_set_style_border_width(ui.chart, 0, 0);
    lv_obj_set_style_bg_opa(ui.chart, LV_OPA_TRANSP, 0);
    lv_obj_set_style_line_width(ui.chart, 3, LV_PART_ITEMS);
    lv_obj_set_style_size(ui.chart, 0, 0, LV_PART_INDICATOR);
    ui.series = lv_chart_add_series(ui.chart, LINE_COLOR, LV_CHART_AXIS_PRIMARY_Y);

    for (int k = 0; k < Y_TICKS; ++k) {
        lv_obj_t* l = lv_label_create(scr);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(l, MUTED, 0);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_width(l, 64);
        lv_obj_set_pos(l, CHART_X - 74, CHART_Y + k * CHART_H / (Y_TICKS - 1) - 10);
        lv_label_set_text(l, "");
        ui.y_labels[k] = l;
    }
    for (int k = 0; k < X_TICKS; ++k) {
        lv_obj_t* l = lv_label_create(scr);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(l, MUTED, 0);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_width(l, 110);
        lv_obj_set_pos(l, CHART_X + k * CHART_W / (X_TICKS - 1) - 55, CHART_Y + CHART_H + 12);
        lv_label_set_text(l, "");
        ui.x_labels[k] = l;
    }

    ui.target_points[0] = {0, 0};
    ui.target_points[1] = {CHART_W, 0};
    ui.target_line = lv_line_create(scr);
    lv_line_set_points(ui.target_line, ui.target_points, 2);
    lv_obj_set_style_line_color(ui.target_line, TARGET_COLOR, 0);
    lv_obj_set_style_line_width(ui.target_line, 2, 0);
    lv_obj_set_style_line_dash_width(ui.target_line, 10, 0);
    lv_obj_set_style_line_dash_gap(ui.target_line, 8, 0);
    lv_obj_add_flag(ui.target_line, LV_OBJ_FLAG_HIDDEN);

    ui.target_text = lv_label_create(scr);
    lv_obj_set_style_text_font(ui.target_text, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(ui.target_text, TARGET_COLOR, 0);
    lv_obj_add_flag(ui.target_text, LV_OBJ_FLAG_HIDDEN);

    ui.overlay = lv_label_create(scr);
    lv_obj_set_style_text_color(ui.overlay, MUTED, 0);
    show_overlay("Connecting...");
}

}  // namespace

void ui_init()
{
    lv_obj_t* scr = lv_screen_active();
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    build(scr);
    update_status();
    lv_timer_create(on_poll_timer, 200, nullptr);
}
