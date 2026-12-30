# Third-party notices

This repository embeds generated font glyph data and uses the following
third-party projects at build time or runtime. The repository itself does not
include a separate `LICENSE` file for its own source; add one if you want to
grant explicit reuse rights.

## Noto Sans CJK SC Medium

The files `src/font_ui16.c`, `src/font_ui24.c`, `src/font_digits48.c` and
`src/font_digits88.c` contain glyph subsets generated from **Noto Sans CJK SC
Medium**. The font is licensed under the SIL Open Font License, Version 1.1.
The full license text is in `LICENSES/OFL-NotoSansCJK.txt`.

- Project: https://github.com/notofonts/noto-cjk
- License: https://scripts.sil.org/OFL

## Build/runtime libraries

These libraries are not vendored in this repository; install them separately
through the Arduino Library Manager or their upstream release archives.

- **LVGL 8.4.0** — MIT License — https://github.com/lvgl/lvgl
- **TFT_eSPI 2.5.43** — MIT License — https://github.com/Bodmer/TFT_eSPI
- **ArduinoJson 7.4.3** — MIT License — https://github.com/bblanchon/ArduinoJson
- **Arduino ESP32 core** — LGPL-2.1 (and component licenses included upstream) — https://github.com/espressif/arduino-esp32

## Weather data

Weather values are provided by **Open-Meteo**. Weather data by Open-Meteo.com
is licensed under CC BY 4.0 (https://open-meteo.com/). The relay keeps its
request volume small and performs a five-minute cache.
