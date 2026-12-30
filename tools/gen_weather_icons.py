#!/usr/bin/env python3
"""Generate 48x48 8-bit alpha weather icons for LVGL."""
from pathlib import Path
import math
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "src" / "weather_icons.c"
HDR = ROOT / "src" / "weather_icons.h"
SIZE = 48
SCALE = 4
SS = SIZE * SCALE


def P(v):
    return int(round(v * SCALE))


def ellipse(d, cx, cy, rx, ry=None, fill=255):
    if ry is None:
        ry = rx
    d.ellipse((P(cx - rx), P(cy - ry), P(cx + rx), P(cy + ry)), fill=fill)


def line(d, pts, width=3, fill=255):
    d.line([(P(x), P(y)) for x, y in pts], fill=fill, width=P(width), joint="curve")


def arc(d, cx, cy, rx, ry, start, end, width=3, fill=255):
    d.arc((P(cx - rx), P(cy - ry), P(cx + rx), P(cy + ry)), start, end, fill=fill, width=P(width))


def rrect(d, x0, y0, x1, y1, radius, fill=255):
    d.rounded_rectangle((P(x0), P(y0), P(x1), P(y1)), radius=P(radius), fill=fill)


def cloud(d, cx, cy, s=1.0, fill=255):
    # Union of three circles and a rounded base.
    ellipse(d, cx - 8 * s, cy + 2 * s, 8 * s, 8 * s, fill)
    ellipse(d, cx, cy - 4 * s, 10 * s, 10 * s, fill)
    ellipse(d, cx + 9 * s, cy + 1 * s, 7 * s, 7 * s, fill)
    rrect(d, cx - 15 * s, cy + 2 * s, cx + 14 * s, cy + 11 * s, 5 * s, fill)


def snowflake(d, x, y, r=4):
    w = 2
    line(d, [(x - r, y), (x + r, y)], w)
    line(d, [(x, y - r), (x, y + r)], w)
    line(d, [(x - r * 0.7, y - r * 0.7), (x + r * 0.7, y + r * 0.7)], w)
    line(d, [(x - r * 0.7, y + r * 0.7), (x + r * 0.7, y - r * 0.7)], w)


def sun(d, cx, cy, r=8.5, rays=True):
    ellipse(d, cx, cy, r, r)
    if rays:
        for i in range(8):
            a = math.radians(i * 45)
            r0, r1 = r + 4.5, r + 8.5
            line(d, [(cx + math.cos(a) * r0, cy + math.sin(a) * r0),
                     (cx + math.cos(a) * r1, cy + math.sin(a) * r1)], 3)


def icon_sun():
    im = Image.new("L", (SS, SS), 0)
    d = ImageDraw.Draw(im)
    sun(d, 24, 24, 9)
    return im.resize((SIZE, SIZE), Image.Resampling.LANCZOS)


def icon_partly():
    im = Image.new("L", (SS, SS), 0)
    d = ImageDraw.Draw(im)
    sun(d, 15.5, 15, 6.2, True)
    cloud(d, 28.5, 30, 0.92)
    return im.resize((SIZE, SIZE), Image.Resampling.LANCZOS)


def icon_cloud():
    im = Image.new("L", (SS, SS), 0)
    d = ImageDraw.Draw(im)
    cloud(d, 24, 25, 1.05)
    return im.resize((SIZE, SIZE), Image.Resampling.LANCZOS)


def icon_fog():
    im = Image.new("L", (SS, SS), 0)
    d = ImageDraw.Draw(im)
    cloud(d, 24, 18, 0.8)
    line(d, [(7, 32), (41, 32)], 3)
    line(d, [(11, 38), (37, 38)], 3)
    line(d, [(15, 44), (33, 44)], 3)
    return im.resize((SIZE, SIZE), Image.Resampling.LANCZOS)


def icon_rain():
    im = Image.new("L", (SS, SS), 0)
    d = ImageDraw.Draw(im)
    cloud(d, 24, 22, 0.95)
    for x in (17, 24, 31):
        line(d, [(x, 36), (x - 2.5, 43)], 3)
    return im.resize((SIZE, SIZE), Image.Resampling.LANCZOS)


def icon_snow():
    im = Image.new("L", (SS, SS), 0)
    d = ImageDraw.Draw(im)
    cloud(d, 24, 20, 0.92)
    snowflake(d, 15, 37, 3.8)
    snowflake(d, 24, 41, 3.8)
    snowflake(d, 33, 37, 3.8)
    return im.resize((SIZE, SIZE), Image.Resampling.LANCZOS)


def icon_sleet():
    im = Image.new("L", (SS, SS), 0)
    d = ImageDraw.Draw(im)
    cloud(d, 24, 20, 0.92)
    line(d, [(15, 36), (13, 43)], 3)
    snowflake(d, 31, 40, 4)
    return im.resize((SIZE, SIZE), Image.Resampling.LANCZOS)


def icon_thunder():
    im = Image.new("L", (SS, SS), 0)
    d = ImageDraw.Draw(im)
    cloud(d, 24, 20, 0.92)
    d.polygon([(P(26), P(30)), (P(18), P(41)), (P(23), P(41)),
               (P(19), P(48)), (P(31), P(35)), (P(25), P(35))], fill=255)
    return im.resize((SIZE, SIZE), Image.Resampling.LANCZOS)


def icon_hail():
    im = Image.new("L", (SS, SS), 0)
    d = ImageDraw.Draw(im)
    cloud(d, 24, 20, 0.92)
    ellipse(d, 15, 38, 2.6)
    ellipse(d, 24, 43, 2.6)
    ellipse(d, 33, 38, 2.6)
    return im.resize((SIZE, SIZE), Image.Resampling.LANCZOS)


def icon_wind():
    im = Image.new("L", (SS, SS), 0)
    d = ImageDraw.Draw(im)
    for row, amp, start, end, phase in ((14, 2.0, 5, 39, 0.0),
                                        (25, 2.4, 9, 43, 0.8),
                                        (36, 2.0, 5, 36, 1.6)):
        pts = []
        for i in range(65):
            x = start + (end - start) * i / 64
            y = row + amp * math.sin((i / 64) * 2 * math.pi + phase)
            pts.append((x, y))
        line(d, pts, 3)
        # little curled tip, keeping it readable as wind
        if row == 14:
            arc(d, 36, 8, 6, 6, 250, 90, 3)
        elif row == 25:
            arc(d, 40, 30, 6, 6, 270, 100, 3)
    return im.resize((SIZE, SIZE), Image.Resampling.LANCZOS)


ICONS = [
    ("sun", "WEATHER_ICON_SUN", icon_sun),
    ("partly", "WEATHER_ICON_PARTLY", icon_partly),
    ("cloud", "WEATHER_ICON_CLOUD", icon_cloud),
    ("fog", "WEATHER_ICON_FOG", icon_fog),
    ("rain", "WEATHER_ICON_RAIN", icon_rain),
    ("snow", "WEATHER_ICON_SNOW", icon_snow),
    ("sleet", "WEATHER_ICON_SLEET", icon_sleet),
    ("thunder", "WEATHER_ICON_THUNDER", icon_thunder),
    ("hail", "WEATHER_ICON_HAIL", icon_hail),
    ("wind", "WEATHER_ICON_WIND", icon_wind),
]

HEADER = """#ifndef WEATHER_ICONS_H
#define WEATHER_ICONS_H

#include <lvgl.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    WEATHER_ICON_SUN = 0,
    WEATHER_ICON_PARTLY,
    WEATHER_ICON_CLOUD,
    WEATHER_ICON_FOG,
    WEATHER_ICON_RAIN,
    WEATHER_ICON_SNOW,
    WEATHER_ICON_SLEET,
    WEATHER_ICON_THUNDER,
    WEATHER_ICON_HAIL,
    WEATHER_ICON_WIND,
} weather_icon_id_t;

const lv_img_dsc_t *weather_icon_get(int code, const char *text);

#ifdef __cplusplus
}
#endif

#endif
"""

out = []
out.append('#include "weather_icons.h"')
out.append('#include <string.h>')
out.append('')
out.append('#define ICON_W 48')
out.append('#define ICON_H 48')
out.append('')
for name, enum, fn in ICONS:
    im = fn()
    data = list(im.getdata())
    out.append("static const uint8_t icon_%s_map[ICON_W * ICON_H] = {" % name)
    for i in range(0, len(data), 16):
        out.append("    " + ", ".join(str(v) for v in data[i:i + 16]) + ",")
    out.append("};")
    out.append("")
    out.append("static const lv_img_dsc_t icon_%s = {" % name)
    out.append("    .header = { .cf = LV_IMG_CF_ALPHA_8BIT, .always_zero = 0,")
    out.append("                .reserved = 0, .w = ICON_W, .h = ICON_H },")
    out.append("    .data_size = sizeof(icon_%s_map)," % name)
    out.append("    .data = icon_%s_map," % name)
    out.append("};")
    out.append("")

out.append("const lv_img_dsc_t *weather_icon_get(int code, const char *text)")
out.append("{")
out.append('    if (text && strstr(text, "风") != NULL) return &icon_wind;')
out.append("    if (code == 0) return &icon_sun;")
out.append("    if (code == 1) return &icon_partly;")
out.append("    if (code == 2 || code == 3) return &icon_cloud;")
out.append("    if (code == 45 || code == 48) return &icon_fog;")
out.append("    if (code == 56 || code == 57 || code == 66 || code == 67) return &icon_sleet;")
out.append("    if ((code >= 51 && code <= 55) || (code >= 61 && code <= 65) ||")
out.append("        (code >= 80 && code <= 82)) return &icon_rain;")
out.append("    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return &icon_snow;")
out.append("    if (code == 95) return &icon_thunder;")
out.append("    if (code == 96 || code == 99) return &icon_hail;")
out.append("    return &icon_cloud;")
out.append("}")
out.append("")

HDR.write_text(HEADER)
OUT.write_text("\n".join(out))

# Visual contact sheet (white on dark, 3x for readability).
sheet = Image.new("L", (SIZE * 5, SIZE * 2), 18)
for i, (name, enum, fn) in enumerate(ICONS):
    im = fn()
    sheet.paste(im, ((i % 5) * SIZE, (i // 5) * SIZE))
sheet.resize((SIZE * 5 * 3, SIZE * 2 * 3), Image.Resampling.NEAREST).save(
    ROOT / "preview_weather_icons.png")
print("wrote", OUT, HDR, "and preview_weather_icons.png")
