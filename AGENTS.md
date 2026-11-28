# AGENTS.md

Guidance for AI coding agents working in this repo. `CLAUDE.md` is a symlink to this file.

## What this is

Small learning sketches for the **M5Stack Tab5** (ESP32-P4 SoC, 5" 1280x720 MIPI-DSI touchscreen,
32 MB PSRAM, 16 MB flash). Each sketch in `sketches/NN_name/` is a standalone ESP-IDF project
using the [M5Unified](https://components.espressif.com/components/m5stack/m5unified) component,
written in an Arduino-like `setup()` / `loop()` style called from `app_main()`.

## Toolchain

- ESP-IDF is installed by `eim` (Espressif Install Manager, via Homebrew) under `~/.espressif`.
  Versions present: v5.4.1, **v5.5.4 (default — use this)**, v6.1.
- Activate in every shell command (state does not persist between commands):
  `source ~/.espressif/tools/activate_idf_v5.5.4.sh`
- Board serial port: `/dev/cu.usbmodem31201` (USB-Serial/JTAG). Re-check with `ls /dev/cu.usbmodem*`
  if it is missing.

## Build / flash

```sh
source ~/.espressif/tools/activate_idf_v5.5.4.sh
cd sketches/NN_name
idf.py build
idf.py -p /dev/cu.usbmodem31201 flash
```

`idf.py monitor` needs a TTY; to read boot logs non-interactively, open the port with pyserial
from the IDF venv's `python` and read for a few seconds.

## Creating a new sketch

Copy the layout of `sketches/01_hello_touch/`: top-level `CMakeLists.txt`, `sdkconfig.defaults`,
`main/CMakeLists.txt`, `main/idf_component.yml`, `main/main.cpp`. Rename the `project()` name.
Number sketches sequentially.

For LVGL sketches, start from `sketches/02_lvgl_chart/` instead: its `sdkconfig.defaults` adds
LVGL fonts, system malloc (so LVGL can use PSRAM), the 1.5 MB app partition
(`CONFIG_PARTITION_TABLE_SINGLE_APP_LARGE`) and a 32 KB main-task stack (the default 3.5 KB
overflows as soon as LVGL renders); its `main.cpp` has the LVGL ↔ M5GFX/M5Unified glue.

For Wi-Fi, copy `sketches/03_wifi/`: `esp_hosted` 1.4.0 + `esp_wifi_remote` 0.8.5 are pinned to
match the esp-hosted firmware on the Tab5's ESP32-C6 (don't upgrade one side alone), and its
`sdkconfig.defaults` holds the SDIO pins from M5Stack's demo. In 4-bit mode D1 must be set via
`CONFIG_ESP_HOSTED_SDIO_PRIV_PIN_D1_4BIT_BUS=10`, otherwise it silently lands on GPIO 15 (the C6
reset pin). `M5.begin()` already powers the C6 (WLAN_PWR_EN). `pi5ha.local` resolves via lwIP's
built-in mDNS queries (~1 s per lookup).

For live-data sketches, start from `sketches/04_live_chart/`: it combines 02's LVGL setup and
03's Wi-Fi, keeps networking in its own task (`net.cpp`) and hands results to LVGL via
mutex-guarded slots polled from an LVGL timer (LVGL is not thread-safe; only touch it from the
main loop). It uses a custom `partitions.csv` with a 4 MB app slot because LVGL + Wi-Fi overflow
the 1.5 MB "large" table.

Shared code lives in `components/` (currently `temp_api`, the API parser). Sketches pick it up
with `set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../components")` in their top-level
`CMakeLists.txt` and `REQUIRES temp_api`.

## Secrets

Wi-Fi credentials and the API base URL live in `common/secrets.h`, which is git-ignored.
`common/secrets.example.h` is the committed template. Sketches add `../../../common` to their
include dirs and `#include "secrets.h"`. Never commit `secrets.h`, print its values, or copy
them into other files.

## Temperature API

The Tab5 reads temperatures only over HTTP from the home server's read-only JSON API
(no MQTT, no direct Postgres). The contract is GitHub issue #1 of this repo.
`components/temp_api` parses it; reuse it rather than writing another parser.

## Hardware gotchas

- **Chip revision:** the Tab5 has an ESP32-P4 **rev 1.3**. IDF ≥ 5.5 defaults to rev 3+, and
  esptool refuses to flash. Every sketch's `sdkconfig.defaults` must contain
  `CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y` and `CONFIG_ESP32P4_REV_MIN_100=y`.
- After changing `sdkconfig.defaults`, delete `sdkconfig` before rebuilding, or the change is ignored.
- IDF builds with `-Werror=format`: `int32_t` is `long` here, so cast to `int` or use `PRId32`.
- There are two display variants (ILI9881C and ST7121/ST7123); M5GFX auto-detects. Do not
  hard-code a panel driver.

## Rules for agents

**Never, under any circumstances:**
- Burn eFuses (`espefuse.py`, `idf.py efuse-*`). This is permanent and can brick the board.
- Enable secure boot or flash encryption (`CONFIG_SECURE_BOOT*`, `CONFIG_SECURE_FLASH_ENC*`,
  `espsecure.py`, `--encrypt`). Also permanent.
- Erase the whole flash (`erase_flash`, `idf.py erase-flash`) unless the user explicitly asks.
- Modify, delete or reinstall anything under `~/.espressif` or Homebrew packages.

**Ask first:**
- Flashing the board (it overwrites whatever is on it, including the factory demo).
- `git commit`, `git push`, installing packages (`brew`, `eim`, `pip`).

**Fine without asking:** reading files, editing sketch sources, `idf.py build` / `set-target` /
`size` / `fullclean`, read-only esptool queries (`chip_id`, `flash_id`, `read_mac`).

Other conventions:
- Never overwrite an existing file blindly (`cat >`); check `git status` / read it first.
- Keep sketches small and self-contained; one idea per sketch.
- `build/`, `managed_components/`, `sdkconfig`, `dependencies.lock` are generated and git-ignored.
