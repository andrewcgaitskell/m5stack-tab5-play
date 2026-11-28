// Sketch 02: LVGL temperature overview + history chart, using fake data in
// the home server API's exact JSON format. No networking yet.
//
// LVGL renders into small buffers; M5GFX pushes them to the Tab5 panel and
// M5Unified supplies touch, so LVGL never needs Tab5-specific drivers.
#include <M5Unified.h>
#include <lvgl.h>

#include <cstdlib>
#include <ctime>

#include <esp_heap_caps.h>
#include <esp_timer.h>

#if __has_include("secrets.h")
#include "secrets.h"
#else
#error "Missing common/secrets.h: copy common/secrets.example.h to common/secrets.h and fill it in."
#endif

#include "ui.h"

namespace {

constexpr int BUF_LINES = 60;  // rows per LVGL draw buffer

uint32_t tick_ms() { return (uint32_t)(esp_timer_get_time() / 1000); }

void flush_cb(lv_display_t* disp, const lv_area_t* area, uint8_t* px_map)
{
    int32_t w = lv_area_get_width(area);
    int32_t h = lv_area_get_height(area);
    // LVGL's RGB565 is native-endian, which is lgfx::rgb565_t.
    M5.Display.pushImage(area->x1, area->y1, w, h, (const lgfx::rgb565_t*)px_map);
    lv_display_flush_ready(disp);
}

void touch_cb(lv_indev_t*, lv_indev_data_t* data)
{
    // M5.update() in the main loop refreshes this before LVGL reads it.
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

    lv_theme_t* theme = lv_theme_default_init(disp, lv_palette_main(LV_PALETTE_BLUE),
                                              lv_palette_main(LV_PALETTE_ORANGE), true,
                                              &lv_font_montserrat_20);
    lv_display_set_theme(disp, theme);

    lv_indev_t* touch = lv_indev_create();
    lv_indev_set_type(touch, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(touch, touch_cb);
}

}  // namespace

extern "C" void app_main(void)
{
    auto cfg = M5.config();
    M5.begin(cfg);
    M5.Display.setRotation(1);  // landscape, 1280x720
    M5.Display.setBrightness(160);

    // UK local time for chart labels (API times are UTC epoch seconds).
    setenv("TZ", "GMT0BST,M3.5.0/1,M10.5.0", 1);
    tzset();

    lvgl_init();
    ui_init("fake data (API: " API_BASE_URL ")");

    for (;;) {
        M5.update();
        uint32_t wait_ms = lv_timer_handler();
        M5.delay(wait_ms < 5 ? 5 : (wait_ms > 30 ? 30 : wait_ms));
    }
}
