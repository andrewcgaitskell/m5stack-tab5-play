# m5stack-tab5-play
## Building a sketch

Each sketch in `sketches/` is a standalone ESP-IDF project using [M5Unified](https://components.espressif.com/components/m5stack/m5unified).

```sh
source ~/.espressif/tools/activate_idf_v5.5.4.sh
cd sketches/01_hello_touch
idf.py -p /dev/cu.usbmodem31201 flash monitor   # Ctrl-] to exit monitor
```

Note: the Tab5 uses an ESP32-P4 **rev 1.3** chip. IDF 5.5+ targets rev 3 by default, so each
sketch's `sdkconfig.defaults` sets `CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y`. If you change
`sdkconfig.defaults`, delete `sdkconfig` before rebuilding.
