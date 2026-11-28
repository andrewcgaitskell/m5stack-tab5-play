// Sketch 01: hello + touch-to-draw on the M5Stack Tab5
#include <M5Unified.h>

static void drawHeader()
{
    M5.Display.fillScreen(TFT_BLACK);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.setTextSize(4);
    M5.Display.setCursor(20, 20);
    M5.Display.println("Hello, Tab5!");
    M5.Display.setTextSize(2);
    M5.Display.setCursor(20, 80);
    M5.Display.printf("%d x %d  -  touch to draw, long-press to clear",
                      (int)M5.Display.width(), (int)M5.Display.height());
}

static void setup()
{
    auto cfg = M5.config();
    M5.begin(cfg);
    M5.Display.setRotation(1);   // landscape
    M5.Display.setBrightness(160);
    drawHeader();
}

static void loop()
{
    M5.update();
    static uint16_t hue = 0;

    for (int i = 0; i < M5.Touch.getCount(); ++i) {
        auto t = M5.Touch.getDetail(i);
        if (t.wasHold()) { drawHeader(); continue; }
        if (t.isPressed()) {
            hue = (hue + 3) % 360;
            // simple HSV-ish rainbow
            uint8_t r = (uint8_t)(127 + 127 * cosf(hue * 0.01745f));
            uint8_t g = (uint8_t)(127 + 127 * cosf((hue - 120) * 0.01745f));
            uint8_t b = (uint8_t)(127 + 127 * cosf((hue + 120) * 0.01745f));
            M5.Display.fillCircle(t.x, t.y, 12, M5.Display.color565(r, g, b));
        }
    }
    M5.delay(5);
}

extern "C" void app_main(void)
{
    setup();
    for (;;) loop();
}
