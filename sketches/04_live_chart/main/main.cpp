// Sketch 04: live temperatures from the home server's read-only JSON API
// (GitHub issue #1), drawn with LVGL. Combines sketch 02's UI with sketch
// 03's Wi-Fi; networking runs in its own task (net.cpp).
#include <M5Unified.h>
#include <lvgl.h>

#include <cstdlib>
#include <cstring>
#include <ctime>

#include <esp_heap_caps.h>
#include <esp_timer.h>

#if __has_include("secrets.h")
#include "secrets.h"
#else
#error "Missing common/secrets.h: copy common/secrets.example.h to common/secrets.h and fill it in."
#endif

#include "net.h"
#include "ui.h"

namespace {

constexpr int BUF_LINES = 60;

uint32_t tick_ms() { return (uint32_t)(esp_timer_get_time() / 1000); }

void flush_cb(lv_display_t* disp, const lv_area_t* area, uint8_t* px_map)
{
    M5.Display.pushImage(area->x1, area->y1, lv_area_get_width(area), lv_area_get_height(area),
                         (const lgfx::rgb565_t*)px_map);
    lv_display_flush_ready(disp);
}

void touch_cb(lv_indev_t*, lv_indev_data_t* data)
{
    if (M5.Touch.getCount() > 0) {
        auto t = M5.Touch.getDetail(0);
        data->point.x = t.x;
        data->point.y = t.y;
        data->state = t.isPressed() ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

void lvgl_init()
{
    lv_init();
    lv_tick_set_cb(tick_ms);

    const int32_t w = M5.Display.width();
    const int32_t h = M5.Display.height();
    const size_t buf_bytes = w * BUF_LINES * sizeof(uint16_t);
    void* buf1 = heap_caps_malloc(buf_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    void* buf2 = heap_caps_malloc(buf_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    assert(buf1 && buf2);

    lv_display_t* disp = lv_display_create(w, h);
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(disp, flush_cb);
    lv_display_set_buffers(disp, buf1, buf2, buf_bytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_theme(disp, lv_theme_default_init(disp, lv_palette_main(LV_PALETTE_BLUE),
                                                     lv_palette_main(LV_PALETTE_ORANGE), true,
                                                     &lv_font_montserrat_20));

    lv_indev_t* touch = lv_indev_create();
    lv_indev_set_type(touch, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(touch, touch_cb);
}

bool secrets_filled_in()
{
    return strlen(WIFI_SSID) > 0 && strcmp(WIFI_SSID, "your-wifi-name") != 0;
}

}  // namespace

extern "C" void app_main(void)
{
    auto cfg = M5.config();
    M5.begin(cfg);  // also powers the ESP32-C6 Wi-Fi chip
    M5.Display.setRotation(1);
    M5.Display.setBrightness(160);

    setenv("TZ", "GMT0BST,M3.5.0/1,M10.5.0", 1);  // UK; API times are UTC
    tzset();

    lvgl_init();

    if (!secrets_filled_in()) {
        lv_obj_t* l = lv_label_create(lv_screen_active());
        lv_label_set_text(l, "Fill in WIFI_SSID / WIFI_PASSWORD in common/secrets.h, rebuild and reflash.");
        lv_obj_center(l);
    } else {
        net_start();
        ui_init();
    }

    for (;;) {
        M5.update();
        uint32_t wait_ms = lv_timer_handler();
        M5.delay(wait_ms < 5 ? 5 : (wait_ms > 30 ? 30 : wait_ms));
    }
}
