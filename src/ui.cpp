/* ESP32 dashboard UI, built on LVGL 8.4 for the 320x240 ST7789.
 * Includes NTP clock, LLM quota page, real Wi-Fi manager, settings and about.
 * The non-UI network code lives in net.cpp. */
#include "ui.h"

#include <Arduino.h>
#include <lvgl.h>
#include <Preferences.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "weather_icons.h"

extern "C" {
#include "net.h"
#include "llm_data.h"
}

LV_FONT_DECLARE(font_ui24);
LV_FONT_DECLARE(font_ui16);
LV_FONT_DECLARE(font_digits48);
LV_FONT_DECLARE(font_digits88);

#define W 320
#define H 240
#define C_BG      0x000000
#define C_FG      0xFFFFFF
#define C_MUTED   0xA8A8A8
#define C_CARD    0x141414
#define C_CARD_SEL 0x242424
#define C_LINE    0x3A3A3A

static ui_page_t s_page = UI_PAGE_HOME;
static void render_page(ui_page_t page);
static lv_obj_t *s_dim = NULL;
static uint32_t s_last_ms = 0;

/* ------------------------------------------------------------ preferences */
typedef struct {
    const char *name;
    float lat;
    float lon;
} city_info_t;

static const city_info_t s_cities[] = {
    { "北京", 39.9042f, 116.4074f },
    { "上海", 31.2304f, 121.4737f },
    { "深圳", 22.5431f, 114.0579f },
    { "广州", 23.1291f, 113.2644f },
    { "杭州", 30.2741f, 120.1551f },
    { "成都", 30.5728f, 104.0668f },
    { "武汉", 30.5928f, 114.3055f },
    { "西安", 34.3416f, 108.9398f },
    { "南京", 32.0603f, 118.7969f },
    { "重庆", 29.5630f, 106.5516f },
    { "苏州", 31.2989f, 120.5853f },
    { "天津", 39.0842f, 117.2009f },
};
#define CITY_COUNT ((int)(sizeof(s_cities) / sizeof(s_cities[0])))

typedef struct {
    int brightness;
    int invert;
    int autosleep;
    int motion;
    int city;
} ui_prefs_t;

static ui_prefs_t s_prefs = { 80, 0, 0, 100, 0 };
static Preferences s_pref_store;

static void prefs_default(void)
{
    s_prefs.brightness = 80;
    s_prefs.invert = 0;
    s_prefs.autosleep = 0;
    s_prefs.motion = 100;
    s_prefs.city = 0;
}

static void prefs_load(void)
{
    s_pref_store.begin("espui", false);
    s_prefs.brightness = s_pref_store.getInt("bright", 80);
    s_prefs.invert = s_pref_store.getInt("invert", 0);
    s_prefs.autosleep = s_pref_store.getInt("sleep", 0);
    s_prefs.motion = s_pref_store.getInt("motion", 100);
    s_prefs.city = s_pref_store.getInt("city", 0);
    if (s_prefs.city < 0 || s_prefs.city >= CITY_COUNT) s_prefs.city = 0;
}

static void prefs_save(void)
{
    s_pref_store.putInt("bright", s_prefs.brightness);
    s_pref_store.putInt("invert", s_prefs.invert);
    s_pref_store.putInt("sleep", s_prefs.autosleep);
    s_pref_store.putInt("motion", s_prefs.motion);
    s_pref_store.putInt("city", s_prefs.city);
}

bool ui_get_invert(void) { return s_prefs.invert != 0; }
int  ui_get_autosleep(void) { return s_prefs.autosleep; }
int  ui_get_brightness(void) { return s_prefs.brightness; }
int  ui_get_city(void) { return s_prefs.city; }
const char *ui_get_city_name(void) { return s_cities[s_prefs.city].name; }
float ui_get_city_lat(void) { return s_cities[s_prefs.city].lat; }
float ui_get_city_lon(void) { return s_cities[s_prefs.city].lon; }

/* --------------------------------------------------------------- helpers */
static lv_obj_t *mk_obj(lv_obj_t *parent, int x, int y, int w, int h,
                        uint32_t bg, bool transparent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(o, transparent ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_radius(o, 0, 0);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_set_style_shadow_width(o, 0, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static lv_obj_t *mk_label(lv_obj_t *parent, const char *text,
                          const lv_font_t *font, int x, int y, int w,
                          uint32_t col, lv_text_align_t align)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    lv_obj_set_style_text_align(l, align, 0);
    lv_obj_set_pos(l, x, y);
    lv_obj_set_width(l, w);
    lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
    return l;
}

static void label_set(lv_obj_t *l, const char *s)
{
    if (!l) return;
    const char *old = lv_label_get_text(l);
    if (!old || strcmp(old, s) != 0) lv_label_set_text(l, s);
}

static void apply_dim(void)
{
    if (!s_dim) return;
    int b = s_prefs.brightness;
    if (b < 10) b = 10;
    if (100 < b) b = 100;
    int opa = (100 - b) * 255 / 100;
    lv_obj_set_style_opa(s_dim, (lv_opa_t)opa, 0);
}

static void clear_page(void)
{
    s_dim = NULL;
    lv_obj_t *scr = lv_scr_act();
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_grad_dir(scr, LV_GRAD_DIR_NONE, 0);
}

static void finish_page(void)
{
    lv_obj_t *scr = lv_scr_act();
    s_dim = mk_obj(scr, 0, 0, W, H, C_BG, false);
    lv_obj_clear_flag(s_dim, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_move_foreground(s_dim);
    apply_dim();
}

static void row_style(lv_obj_t *row, lv_obj_t *left, lv_obj_t *right,
                      bool selected)
{
    lv_obj_set_style_bg_color(row, lv_color_hex(selected ? 0xFFFFFF : C_CARD), 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(left, lv_color_hex(selected ? 0x000000 : 0xFFFFFF), 0);
    if (right) lv_obj_set_style_text_color(right, lv_color_hex(selected ? 0x000000 : 0xA8A8A8), 0);
}

static lv_obj_t *mk_row(lv_obj_t *scr, int y)
{
    lv_obj_t *r = mk_obj(scr, 4, y, W - 8, 24, C_CARD, false);
    lv_obj_set_style_radius(r, 4, 0);
    return r;
}

/* --------------------------------------------------------------- home */
typedef struct {
    int sel;
    lv_obj_t *card[4];
    lv_obj_t *time;
} home_ui_t;
static home_ui_t s_home;

static void home_sel_style(void)
{
    for (int i = 0; i < 4; i++) {
        lv_obj_t *c = s_home.card[i];
        if (!c) continue;
        bool on = (i == s_home.sel);
        lv_obj_set_style_border_width(c, on ? 2 : 1, 0);
        lv_obj_set_style_border_color(c, lv_color_hex(on ? 0xFFFFFF : C_LINE), 0);
        lv_obj_set_style_bg_color(c, lv_color_hex(on ? C_CARD_SEL : C_CARD), 0);
    }
}

static void build_home(void)
{
    memset(&s_home, 0, sizeof(s_home));
    lv_obj_t *scr = lv_scr_act();
    mk_label(scr, "ESP32 UI", &font_ui24, 8, 4, 140, C_FG, LV_TEXT_ALIGN_LEFT);
    s_home.time = mk_label(scr, "--:--", &font_ui16, 210, 8, 102, C_MUTED, LV_TEXT_ALIGN_RIGHT);

    const char *names[4] = { "时钟", "LLM用量", "设置", "关于" };
    const char *subs[4] = { "CLOCK", "LLM", "SETTINGS", "ABOUT" };
    int xs[4] = { 12, 168, 12, 168 };
    int ys[4] = { 44, 44, 130, 130 };
    for (int i = 0; i < 4; i++) {
        lv_obj_t *c = mk_obj(scr, xs[i], ys[i], 140, 76, C_CARD, false);
        lv_obj_set_style_radius(c, 8, 0);
        lv_obj_set_style_border_width(c, 1, 0);
        lv_obj_set_style_border_color(c, lv_color_hex(C_LINE), 0);
        s_home.card[i] = c;
        mk_label(c, names[i], &font_ui24, 0, 14, 140, C_FG, LV_TEXT_ALIGN_CENTER);
        mk_label(c, subs[i], &font_ui16, 0, 48, 140, C_MUTED, LV_TEXT_ALIGN_CENTER);
    }
    mk_label(scr, "旋转选择 · OK 打开", &font_ui16, 8, 216, 304, C_MUTED, LV_TEXT_ALIGN_CENTER);
    home_sel_style();
}

static void home_update_time(void)
{
    if (!s_home.time) return;
    net_datetime_t dt;
    char b[16];
    if (net_rtc_get(&dt)) snprintf(b, sizeof(b), "%02d:%02d", dt.hour, dt.min);
    else snprintf(b, sizeof(b), "--:--");
    label_set(s_home.time, b);
}

/* --------------------------------------------------------------- clock */
typedef struct {
    lv_obj_t *top[6], *bot[6], *tl[6], *bl[6];
    lv_obj_t *ltop[6], *lbot[6], *ltl[6], *lbl[6];
    lv_obj_t *shade_t[6], *shade_b[6];
    lv_obj_t *date, *icon, *weather, *wcond, *temp, *unit;
    lv_obj_t *wrun, *wdetail, *wdetail2, *wdetail3, *wpm, *waqi;
    lv_obj_t *aqi_pill, *run_pill, *divider;
    lv_obj_t *panel, *banner, *accent, *footer;
    const lv_img_dsc_t *icon_src;
    int weather_kind;
    uint32_t aqi_col, run_col;
    uint32_t weather_next_ms;
    char cur[6];
    char pending[6];
    float t[6];
    bool flip[6];
} clock_ui_t;
static clock_ui_t s_clock;

#define CLOCK_CARD_W 46
#define CLOCK_CARD_H 68
#define CLOCK_HALF   34
#define CLOCK_FLIP_SEC 0.42f
#define CLOCK_FLIP_SPLIT 0.42f
#define CLOCK_FLIP_STEP 0.06f /* seconds between digit starts */
#define CLOCK_FACE_COLOR 0xF2F8FF

static void clock_init_digit(int i, char c)
{
    char b[2] = { c, 0 };
    s_clock.cur[i] = c;
    s_clock.flip[i] = false;
    s_clock.t[i] = 0.0f;
    lv_obj_set_height(s_clock.top[i], CLOCK_HALF);
    lv_obj_set_height(s_clock.bot[i], CLOCK_HALF);
    lv_label_set_text(s_clock.tl[i], b);
    lv_label_set_text(s_clock.bl[i], b);
    if (s_clock.ltop[i]) {
        lv_obj_add_flag(s_clock.ltop[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_height(s_clock.ltop[i], CLOCK_HALF);
        lv_obj_set_y(s_clock.ltop[i], 0);
        lv_obj_set_y(s_clock.ltl[i], 0);
        lv_label_set_text(s_clock.ltl[i], b);
        lv_obj_set_style_bg_opa(s_clock.shade_t[i], LV_OPA_TRANSP, 0);
    }
    if (s_clock.lbot[i]) {
        lv_obj_add_flag(s_clock.lbot[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_height(s_clock.lbot[i], 1);
        lv_obj_set_y(s_clock.lbot[i], CLOCK_HALF);
        lv_obj_set_y(s_clock.lbl[i], 0);
        lv_label_set_text(s_clock.lbl[i], b);
        lv_obj_set_style_bg_opa(s_clock.shade_b[i], LV_OPA_TRANSP, 0);
    }
}

typedef struct {
    uint32_t top, bottom, accent;
} clock_weather_theme_t;

static const clock_weather_theme_t s_clock_themes[] = {
    { 0x17629E, 0x0A2337, 0xFFD166 }, /* clear */
    { 0x2A6B9A, 0x0C2438, 0xFFE08A }, /* partly cloudy */
    { 0x3A5C7A, 0x121C2A, 0xDCE9F5 }, /* cloudy */
    { 0x4A5F68, 0x141C20, 0xD7E2E8 }, /* fog */
    { 0x1B4E88, 0x081A30, 0x7DD3FC }, /* rain */
    { 0x3F6F8F, 0x0D2235, 0xE0F4FF }, /* snow */
    { 0x47708A, 0x0D2235, 0xD9F1FF }, /* sleet */
    { 0x4A2F7A, 0x140C28, 0xD4A8FF }, /* thunder */
    { 0x23625E, 0x0A1E24, 0xB8F2E6 }, /* wind */
    { 0x1B3A5C, 0x0B1A2C, 0x8FD3FF }, /* default / loading */
};

static int clock_weather_kind(int code, const char *text)
{
    if (code == 0) return 0;
    if (code == 1 || code == 2) return 1;
    if (code == 3) return 2;
    if (code == 45 || code == 48) return 3;
    if ((code >= 51 && code <= 67) || (code >= 80 && code <= 82)) return 4;
    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return 5;
    if (code >= 95) return 7;
    if (text) {
        if (strstr(text, "雷")) return 7;
        if (strstr(text, "雨夹雪") || strstr(text, "冻雨")) return 6;
        if (strstr(text, "雨")) return 4;
        if (strstr(text, "雪")) return 5;
        if (strstr(text, "雾") || strstr(text, "霾")) return 3;
        if (strstr(text, "风")) return 8;
        if (strstr(text, "云") || strstr(text, "阴")) return 2;
    }
    return 0;
}

static const char *clock_wind_dir(float deg)
{
    static const char *D[] = { "北风", "东北风", "东风", "东南风", "南风", "西南风", "西风", "西北风" };
    while (deg < 0) deg += 360.0f;
    while (deg >= 360.0f) deg -= 360.0f;
    return D[(int)((deg + 22.5f) / 45.0f) % 8];
}

static int clock_wind_level(float kmh)
{
    static const float LIMIT[] = { 1, 6, 12, 20, 29, 39, 50, 62, 75, 89, 103, 118 };
    if (kmh <= 0) return 0;
    for (int i = 0; i < (int)(sizeof(LIMIT) / sizeof(LIMIT[0])); i++) {
        if (kmh < LIMIT[i]) return i;
    }
    return 12;
}

static void clock_apply_theme(int kind)
{
    if (kind < 0 || kind >= (int)(sizeof(s_clock_themes) / sizeof(s_clock_themes[0])))
        kind = 9;
    const clock_weather_theme_t *t = &s_clock_themes[kind];
    if (s_clock.panel) {
        lv_obj_set_style_bg_color(s_clock.panel, lv_color_hex(t->top), 0);
        lv_obj_set_style_bg_grad_color(s_clock.panel, lv_color_hex(t->bottom), 0);
        lv_obj_set_style_bg_grad_dir(s_clock.panel, LV_GRAD_DIR_VER, 0);
        lv_obj_set_style_border_color(s_clock.panel, lv_color_hex(t->accent), 0);
    }
    if (s_clock.banner) {
        lv_obj_set_style_bg_color(s_clock.banner, lv_color_hex(0x091827), 0);
        lv_obj_set_style_bg_grad_color(s_clock.banner, lv_color_hex(t->top), 0);
        lv_obj_set_style_bg_grad_dir(s_clock.banner, LV_GRAD_DIR_HOR, 0);
    }
    if (s_clock.accent) lv_obj_set_style_bg_color(s_clock.accent, lv_color_hex(t->accent), 0);
    if (s_clock.footer) {
        lv_obj_set_style_bg_color(s_clock.footer, lv_color_hex(t->bottom), 0);
        lv_obj_set_style_bg_grad_color(s_clock.footer, lv_color_hex(t->top), 0);
        lv_obj_set_style_bg_grad_dir(s_clock.footer, LV_GRAD_DIR_HOR, 0);
    }
    if (s_clock.icon) lv_obj_set_style_img_recolor(s_clock.icon, lv_color_hex(t->accent), 0);
    if (s_clock.divider) lv_obj_set_style_bg_color(s_clock.divider, lv_color_hex(t->accent), 0);
    if (s_clock.wcond) lv_obj_set_style_text_color(s_clock.wcond, lv_color_hex(t->accent), 0);
    if (s_clock.unit) lv_obj_set_style_text_color(s_clock.unit, lv_color_hex(t->accent), 0);
    /* Tint the page background toward the current weather palette. */
    lv_obj_set_style_bg_color(lv_scr_act(), lv_color_hex(0x050B14), 0);
    lv_obj_set_style_bg_grad_color(lv_scr_act(), lv_color_hex(t->bottom), 0);
    lv_obj_set_style_bg_grad_dir(lv_scr_act(), LV_GRAD_DIR_VER, 0);
}

static void clock_layout_temp(bool valid)
{
    if (!s_clock.temp || !s_clock.unit) return;
    const char *tt = lv_label_get_text(s_clock.temp);
    if (!tt) tt = "";
    int n = (int)strlen(tt);
    /* Single positive digits get the large 88px face; negative and 2-digit
     * values use 48px so they never crowd the AQI/wind column. */
    bool big = valid && n == 1 && tt[0] >= '0' && tt[0] <= '9';
    const lv_font_t *f = big ? &font_digits88 : &font_digits48;
    const lv_font_t *uf = big ? &font_ui24 : &font_ui16;
    int x = big ? 60 : 58;
    int y = big ? 0 : 16;
    lv_obj_set_style_text_font(s_clock.temp, f, 0);
    lv_obj_set_style_text_font(s_clock.unit, uf, 0);
    lv_obj_set_pos(s_clock.temp, x, y);
    lv_obj_set_width(s_clock.temp, 120);
    lv_coord_t tw = lv_txt_get_width(tt, (uint32_t)n, f, 0, LV_TEXT_FLAG_NONE);
    int ux = x + (int)tw + (big ? -3 : 0);
    lv_obj_set_pos(s_clock.unit, ux, big ? 10 : 21);
}

static uint32_t clock_run_color(int index)
{
    if (index < 0) return 0xA0B4C8;
    if (index >= 85) return 0x8EF0B0;
    if (index >= 70) return 0x9FD8FF;
    if (index >= 55) return 0xFFD166;
    if (index >= 40) return 0xFF9F43;
    return 0xFF6B6B;
}

static uint32_t clock_aqi_color(int aqi)
{
    if (aqi < 0) return 0xA0B4C8;
    if (aqi <= 50) return 0x5CE68A;      /* 优 */
    if (aqi <= 100) return 0xF6D54A;     /* 良 */
    if (aqi <= 150) return 0xFF9E40;     /* 轻度污染 */
    if (aqi <= 200) return 0xFF6666;     /* 中度污染 */
    if (aqi <= 300) return 0xC58BFF;     /* 重度污染 */
    return 0xFF4D88;                     /* 严重污染 */
}

static void clock_style_pill(lv_obj_t *pill, lv_obj_t *label, uint32_t col)
{
    if (!pill || !label) return;
    lv_obj_set_style_bg_color(pill, lv_color_hex(col), 0);
    lv_obj_set_style_bg_opa(pill, 60, 0);
    lv_obj_set_style_border_color(pill, lv_color_hex(col), 0);
    lv_obj_set_style_border_width(pill, 1, 0);
    lv_obj_set_style_border_opa(pill, 180, 0);
    lv_obj_set_style_radius(pill, 6, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(col), 0);
}

static void build_clock(void)
{
    memset(&s_clock, 0, sizeof(s_clock));
    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x050B14), 0);
    lv_obj_set_style_bg_grad_color(scr, lv_color_hex(0x0B1A2C), 0);
    lv_obj_set_style_bg_grad_dir(scr, LV_GRAD_DIR_VER, 0);

    s_clock.banner = mk_obj(scr, 0, 0, W, 30, 0x0D2B4A, false);
    lv_obj_set_style_bg_grad_color(s_clock.banner, lv_color_hex(0x17629E), 0);
    lv_obj_set_style_bg_grad_dir(s_clock.banner, LV_GRAD_DIR_HOR, 0);
    s_clock.accent = mk_obj(scr, 0, 30, W, 2, 0x33D1F2, false);
    s_clock.weather = mk_label(scr, ui_get_city_name(), &font_ui24, 14, 3, 110, C_FG, LV_TEXT_ALIGN_LEFT);
    s_clock.date = mk_label(scr, "等待网络时间", &font_ui24, 124, 3, 182, C_FG, LV_TEXT_ALIGN_RIGHT);

    int xs[6] = { 5, 53, 113, 161, 221, 269 };
    for (int i = 0; i < 6; i++) {
        lv_obj_t *card = mk_obj(scr, xs[i], 36, CLOCK_CARD_W, CLOCK_CARD_H, CLOCK_FACE_COLOR, false);
        lv_obj_set_style_radius(card, 8, 0);
        lv_obj_set_style_border_width(card, 1, 0);
        lv_obj_set_style_border_color(card, lv_color_hex(0x2B4A68), 0);
        lv_obj_set_style_border_opa(card, LV_OPA_50, 0);
        lv_obj_set_style_shadow_width(card, 7, 0);
        lv_obj_set_style_shadow_color(card, lv_color_hex(0x000000), 0);
        lv_obj_set_style_shadow_opa(card, LV_OPA_60, 0);
        lv_obj_set_style_shadow_ofs_y(card, 2, 0);
        s_clock.top[i] = mk_obj(card, 0, 0, CLOCK_CARD_W, CLOCK_HALF, 0xFFFFFF, false);
        s_clock.bot[i] = mk_obj(card, 0, CLOCK_HALF, CLOCK_CARD_W, CLOCK_HALF, 0xFFFFFF, false);
        lv_obj_clear_flag(s_clock.top[i], LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_clear_flag(s_clock.bot[i], LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_style_bg_opa(s_clock.top[i], LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_opa(s_clock.bot[i], LV_OPA_TRANSP, 0);
        /* One 88px glyph (68px tall) split at the hinge. */
        s_clock.tl[i] = mk_label(s_clock.top[i], "-", &font_digits88, 0, 0, CLOCK_CARD_W, 0x07131F, LV_TEXT_ALIGN_CENTER);
        s_clock.bl[i] = mk_label(s_clock.bot[i], "-", &font_digits88, 0, -CLOCK_HALF, CLOCK_CARD_W, 0x07131F, LV_TEXT_ALIGN_CENTER);

        /* Moving leaves: the old top folds up, then the new bottom opens.
         * Both are solid so they hide the static face behind them. */
        s_clock.ltop[i] = mk_obj(card, 0, 0, CLOCK_CARD_W, CLOCK_HALF, CLOCK_FACE_COLOR, false);
        lv_obj_set_style_radius(s_clock.ltop[i], 8, 0);
        lv_obj_add_flag(s_clock.ltop[i], LV_OBJ_FLAG_HIDDEN);
        s_clock.ltl[i] = mk_label(s_clock.ltop[i], "-", &font_digits88, 0, 0, CLOCK_CARD_W, 0x07131F, LV_TEXT_ALIGN_CENTER);
        s_clock.shade_t[i] = mk_obj(s_clock.ltop[i], 0, 0, CLOCK_CARD_W, CLOCK_HALF, 0x000000, false);
        lv_obj_set_style_radius(s_clock.shade_t[i], 8, 0);
        lv_obj_set_style_bg_opa(s_clock.shade_t[i], LV_OPA_TRANSP, 0);

        s_clock.lbot[i] = mk_obj(card, 0, CLOCK_HALF, CLOCK_CARD_W, 1, CLOCK_FACE_COLOR, false);
        lv_obj_set_style_radius(s_clock.lbot[i], 8, 0);
        lv_obj_add_flag(s_clock.lbot[i], LV_OBJ_FLAG_HIDDEN);
        s_clock.lbl[i] = mk_label(s_clock.lbot[i], "-", &font_digits88, 0, 0, CLOCK_CARD_W, 0x07131F, LV_TEXT_ALIGN_CENTER);
        s_clock.shade_b[i] = mk_obj(s_clock.lbot[i], 0, 0, CLOCK_CARD_W, CLOCK_HALF, 0x000000, false);
        lv_obj_set_style_radius(s_clock.shade_b[i], 8, 0);
        lv_obj_set_style_bg_opa(s_clock.shade_b[i], LV_OPA_TRANSP, 0);

        lv_obj_t *shadow = mk_obj(card, 0, CLOCK_HALF - 2, CLOCK_CARD_W, 5, 0x000000, false);
        lv_obj_set_style_bg_opa(shadow, 40, 0);
        lv_obj_t *hinge = mk_obj(card, 0, CLOCK_HALF - 1, CLOCK_CARD_W, 2, 0x0B1F33, false);
        (void)hinge;
    }
    mk_label(scr, ":", &font_digits48, 100, 52, 12, 0x63DFFF, LV_TEXT_ALIGN_CENTER);
    mk_label(scr, ":", &font_digits48, 208, 52, 12, 0x63DFFF, LV_TEXT_ALIGN_CENTER);

    s_clock.panel = mk_obj(scr, 6, 110, 308, 126, 0x1B3A5C, false);
    lv_obj_set_style_radius(s_clock.panel, 14, 0);
    lv_obj_set_style_border_width(s_clock.panel, 1, 0);
    lv_obj_set_style_border_color(s_clock.panel, lv_color_hex(0x5C8DB0), 0);
    lv_obj_set_style_border_opa(s_clock.panel, LV_OPA_80, 0);
    lv_obj_set_style_shadow_width(s_clock.panel, 10, 0);
    lv_obj_set_style_shadow_color(s_clock.panel, lv_color_hex(0x000000), 0);
    lv_obj_set_style_shadow_opa(s_clock.panel, LV_OPA_50, 0);
    lv_obj_set_style_shadow_ofs_y(s_clock.panel, 3, 0);

    s_clock.icon = lv_img_create(s_clock.panel);
    s_clock.icon_src = weather_icon_get(-1, NULL);
    lv_img_set_src(s_clock.icon, s_clock.icon_src);
    lv_obj_set_pos(s_clock.icon, 8, 10);
    lv_obj_set_style_img_recolor(s_clock.icon, lv_color_white(), 0);
    lv_obj_set_style_img_recolor_opa(s_clock.icon, LV_OPA_COVER, 0);

    s_clock.temp = mk_label(s_clock.panel, "--", &font_digits48, 58, 16, 120, C_FG, LV_TEXT_ALIGN_LEFT);
    s_clock.unit = mk_label(s_clock.panel, "°C", &font_ui16, 132, 21, 32, 0x9FD8FF, LV_TEXT_ALIGN_LEFT);
    s_clock.wcond = mk_label(s_clock.panel, "--", &font_ui24, 10, 72, 134, 0x9FD8FF, LV_TEXT_ALIGN_LEFT);
    s_clock.wdetail = mk_label(s_clock.panel, "高 -- 低 --", &font_ui16, 10, 98, 134, 0xDCE9F5, LV_TEXT_ALIGN_LEFT);

    s_clock.divider = mk_obj(s_clock.panel, 152, 12, 1, 102, 0x8FD3FF, false);
    lv_obj_set_style_bg_opa(s_clock.divider, LV_OPA_20, 0);

    s_clock.wdetail2 = mk_label(s_clock.panel, "湿度 --", &font_ui16, 162, 5, 142, 0xC8D9E8, LV_TEXT_ALIGN_LEFT);
    s_clock.wdetail3 = mk_label(s_clock.panel, "风向 --", &font_ui16, 162, 25, 142, 0xC8D9E8, LV_TEXT_ALIGN_LEFT);
    s_clock.wpm = mk_label(s_clock.panel, "PM2.5 --", &font_ui16, 162, 45, 142, 0xC8D9E8, LV_TEXT_ALIGN_LEFT);

    s_clock.aqi_pill = mk_obj(s_clock.panel, 161, 64, 144, 25, 0xA0B4C8, false);
    s_clock.waqi = mk_label(s_clock.aqi_pill, "AQI --", &font_ui16, 6, 4, 132, 0xA0B4C8, LV_TEXT_ALIGN_LEFT);
    s_clock.run_pill = mk_obj(s_clock.panel, 161, 95, 144, 25, 0xA0B4C8, false);
    s_clock.wrun = mk_label(s_clock.run_pill, "跑步指数 --", &font_ui16, 5, 4, 135, 0xA0B4C8, LV_TEXT_ALIGN_LEFT);

    s_clock.aqi_col = 0xA0B4C8;
    s_clock.run_col = 0xA0B4C8;
    clock_style_pill(s_clock.aqi_pill, s_clock.waqi, s_clock.aqi_col);
    clock_style_pill(s_clock.run_pill, s_clock.wrun, s_clock.run_col);

    s_clock.footer = mk_obj(scr, 0, 236, W, 4, 0x0B1A2C, false);
    s_clock.weather_kind = -1;
    clock_apply_theme(-1);

    for (int i = 0; i < 6; i++) clock_init_digit(i, '-');
    s_clock.cur[0] = 0; /* force first refresh to be instant */
}

static void clock_start_flip(int i, char target, int last_changed)
{
    char old_b[2] = { s_clock.cur[i], 0 };
    char new_b[2] = { target, 0 };
    s_clock.pending[i] = target;
    s_clock.t[i] = -(float)(last_changed - i) * CLOCK_FLIP_STEP / CLOCK_FLIP_SEC;
    s_clock.flip[i] = true;
    lv_obj_set_height(s_clock.top[i], CLOCK_HALF);
    lv_obj_set_height(s_clock.bot[i], CLOCK_HALF);
    lv_label_set_text(s_clock.tl[i], new_b);
    lv_label_set_text(s_clock.bl[i], old_b);
    lv_label_set_text(s_clock.ltl[i], old_b);
    lv_label_set_text(s_clock.lbl[i], new_b);
    lv_obj_set_height(s_clock.ltop[i], CLOCK_HALF);
    lv_obj_set_y(s_clock.ltop[i], 0);
    lv_obj_set_y(s_clock.ltl[i], 0);
    lv_obj_clear_flag(s_clock.ltop[i], LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_bg_opa(s_clock.shade_t[i], LV_OPA_TRANSP, 0);
    lv_obj_add_flag(s_clock.lbot[i], LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_height(s_clock.lbot[i], 1);
    lv_obj_set_y(s_clock.lbot[i], CLOCK_HALF);
    lv_obj_set_y(s_clock.lbl[i], 0);
    lv_obj_set_style_bg_opa(s_clock.shade_b[i], LV_OPA_TRANSP, 0);
}

static void clock_update(void)
{
    if (!s_clock.date) return;
    net_datetime_t dt;
    bool ok = net_rtc_get(&dt);
    static const char *WD[] = { "星期一", "星期二", "星期三", "星期四", "星期五", "星期六", "星期日" };
    char b[40];
    if (ok) {
        snprintf(b, sizeof(b), "%02d月%02d日 %s", dt.month, dt.day, WD[dt.wday % 7]);
    } else {
        snprintf(b, sizeof(b), "等待网络时间");
    }
    label_set(s_clock.date, b);

    char target[6];
    if (ok) {
        target[0] = (char)('0' + (dt.hour / 10));
        target[1] = (char)('0' + (dt.hour % 10));
        target[2] = (char)('0' + (dt.min / 10));
        target[3] = (char)('0' + (dt.min % 10));
        target[4] = (char)('0' + (dt.sec / 10));
        target[5] = (char)('0' + (dt.sec % 10));
    } else {
        for (int i = 0; i < 6; i++) target[i] = '-';
    }

    if (s_prefs.motion <= 0) {
        for (int i = 0; i < 6; i++) {
            if (s_clock.cur[i] == 0 || s_clock.cur[i] != target[i]) {
                clock_init_digit(i, target[i]);
            }
        }
        return;
    }

    /* Digits changing together ripple from right to left. */
    int last_changed = -1;
    for (int i = 0; i < 6; i++) {
        if (s_clock.cur[i] != 0 && s_clock.cur[i] != target[i] && !s_clock.flip[i]) {
            last_changed = i;
        }
    }
    for (int i = 0; i < 6; i++) {
        if (s_clock.cur[i] == 0) {
            clock_init_digit(i, target[i]);
        } else if (s_clock.cur[i] != target[i] && !s_clock.flip[i]) {
            clock_start_flip(i, target[i], last_changed);
        }
    }
}

static void clock_update_weather(void)
{
    if (!s_clock.weather || !s_clock.wcond || !s_clock.temp) return;
    net_weather_t w;
    net_weather_copy(&w);
    char b[64];
    const lv_img_dsc_t *icon = weather_icon_get(-1, NULL);
    int kind = w.valid ? clock_weather_kind(w.code, w.text) : -1;
    if (kind != s_clock.weather_kind) {
        s_clock.weather_kind = kind;
        clock_apply_theme(kind);
    }
    label_set(s_clock.weather, ui_get_city_name());
    if (w.valid) {
        label_set(s_clock.wcond, w.text);
        snprintf(b, sizeof(b), "高 %.0f° 低 %.0f°", w.high, w.low);
        label_set(s_clock.wdetail, b);
        snprintf(b, sizeof(b), "湿度 %.0f%%", w.humidity);
        label_set(s_clock.wdetail2, b);
        snprintf(b, sizeof(b), "%s %d级", clock_wind_dir(w.wind_dir), clock_wind_level(w.wind));
        label_set(s_clock.wdetail3, b);
        snprintf(b, sizeof(b), "%.0f", w.temperature);
        label_set(s_clock.temp, b);

        uint32_t ac = clock_aqi_color(w.aqi);
        if (w.pm2_5 >= 0) snprintf(b, sizeof(b), "PM2.5 %.0f", w.pm2_5);
        else snprintf(b, sizeof(b), "PM2.5 --");
        label_set(s_clock.wpm, b);
        if (ac != s_clock.aqi_col) {
            s_clock.aqi_col = ac;
            clock_style_pill(s_clock.aqi_pill, s_clock.waqi, ac);
        }
        if (w.aqi >= 0) snprintf(b, sizeof(b), "AQI %d %s", w.aqi, w.aqi_level);
        else snprintf(b, sizeof(b), "AQI --");
        label_set(s_clock.waqi, b);

        uint32_t rc = clock_run_color(w.run_index);
        if (rc != s_clock.run_col) {
            s_clock.run_col = rc;
            clock_style_pill(s_clock.run_pill, s_clock.wrun, rc);
        }
        if (w.run_index >= 0) snprintf(b, sizeof(b), "跑步指数 %d %s", w.run_index, w.run_level);
        else snprintf(b, sizeof(b), "跑步指数 --");
        label_set(s_clock.wrun, b);

        icon = weather_icon_get(w.code, w.text);
    } else {
        label_set(s_clock.wcond, "--");
        label_set(s_clock.wdetail, "高 -- 低 --");
        label_set(s_clock.wdetail2, "湿度 --");
        label_set(s_clock.wdetail3, "风向 --");
        label_set(s_clock.wpm, "PM2.5 --");
        label_set(s_clock.waqi, "AQI --");
        label_set(s_clock.wrun, "跑步指数 --");
        label_set(s_clock.temp, "--");
        if (s_clock.aqi_col != 0xA0B4C8) {
            s_clock.aqi_col = 0xA0B4C8;
            clock_style_pill(s_clock.aqi_pill, s_clock.waqi, 0xA0B4C8);
        }
        if (s_clock.run_col != 0xA0B4C8) {
            s_clock.run_col = 0xA0B4C8;
            clock_style_pill(s_clock.run_pill, s_clock.wrun, 0xA0B4C8);
        }
    }
    clock_layout_temp(w.valid);
    if (s_clock.icon && s_clock.icon_src != icon) {
        s_clock.icon_src = icon;
        lv_img_set_src(s_clock.icon, icon);
    }
}

static void clock_tick(float dt)
{
    if (!s_clock.date) return;
    clock_update();
    uint32_t now = millis();
    if ((int32_t)(now - s_clock.weather_next_ms) >= 0) {
        s_clock.weather_next_ms = now + 500;
        clock_update_weather();
    }
    for (int i = 0; i < 6; i++) {
        if (!s_clock.flip[i]) continue;
        s_clock.t[i] += dt / CLOCK_FLIP_SEC;
        float t = s_clock.t[i];
        if (t < 0.0f) continue; /* right-to-left stagger */
        if (t < CLOCK_FLIP_SPLIT) {
            /* The old top leaf folds up toward the hinge.  Its lower edge
             * stays at the hinge while the visible height shrinks. */
            float e = t / CLOCK_FLIP_SPLIT;
            int h = (int)((float)CLOCK_HALF * (1.0f - e * e));
            if (h < 1) h = 1;
            lv_obj_set_height(s_clock.ltop[i], h);
            lv_obj_set_y(s_clock.ltop[i], CLOCK_HALF - h);
            lv_obj_set_y(s_clock.ltl[i], -(CLOCK_HALF - h));
            lv_obj_set_style_bg_opa(s_clock.shade_t[i], (lv_opa_t)(e * 150.0f), 0);
        } else {
            float e = (t - CLOCK_FLIP_SPLIT) / (1.0f - CLOCK_FLIP_SPLIT);
            /* Old top is gone; open the new bottom leaf, then settle with
             * a small bounce at the end. */
            lv_obj_add_flag(s_clock.ltop[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_clock.lbot[i], LV_OBJ_FLAG_HIDDEN);
            float hf;
            if (e < 0.88f) {
                hf = e / 0.88f;
            } else if (e < 1.0f) {
                float b = (e - 0.88f) / 0.12f;
                hf = 1.0f - 0.09f * sinf(b * 3.14159265f);
            } else {
                hf = 1.0f;
            }
            int h = (int)((float)CLOCK_HALF * hf + 0.5f);
            if (h < 1) h = 1;
            lv_obj_set_height(s_clock.lbot[i], h);
            lv_obj_set_y(s_clock.lbot[i], CLOCK_HALF);
            lv_obj_set_y(s_clock.lbl[i], 0);
            lv_obj_set_style_bg_opa(s_clock.shade_b[i],
                                    (lv_opa_t)((1.0f - e) * 140.0f), 0);
            if (t >= 1.0f) {
                char b[2] = { s_clock.pending[i], 0 };
                lv_label_set_text(s_clock.tl[i], b);
                lv_label_set_text(s_clock.bl[i], b);
                lv_obj_add_flag(s_clock.ltop[i], LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(s_clock.lbot[i], LV_OBJ_FLAG_HIDDEN);
                lv_obj_set_style_bg_opa(s_clock.shade_t[i], LV_OPA_TRANSP, 0);
                lv_obj_set_style_bg_opa(s_clock.shade_b[i], LV_OPA_TRANSP, 0);
                s_clock.cur[i] = s_clock.pending[i];
                s_clock.flip[i] = false;
                s_clock.t[i] = 0.0f;
                lv_obj_set_height(s_clock.top[i], CLOCK_HALF);
                lv_obj_set_height(s_clock.bot[i], CLOCK_HALF);
            }
        }
    }
}

/* --------------------------------------------------------------- LLM */
static const char *short_name(const char *id)
{
    if (strcmp(id, "minimaxi") == 0) return "MINI";
    if (strcmp(id, "kimi_code") == 0) return "KIMI";
    if (strcmp(id, "glm_max") == 0) return "GLM";
    if (strcmp(id, "chatgpt") == 0) return "GPT";
    return "LLM";
}

static const char *win_label(const char *id)
{
    if (strcmp(id, "5h") == 0) return "5小时";
    if (strcmp(id, "weekly") == 0) return "7天";
    if (strcmp(id, "monthly") == 0) return "30天";
    if (strcmp(id, "booster") == 0) return "加油包";
    if (strcmp(id, "mcp_monthly") == 0) return "MCP";
    return id;
}

static bool provider_active(const llm_provider_t *p)
{
    return p->enabled && p->status == 1;
}

typedef struct {
    llm_snapshot_t snap;
    int sel;
    int active[4];
    int nactive;
    lv_obj_t *title, *status, *tab[4], *underline, *msg;
    lv_obj_t *arc[3];
    lv_obj_t *dot[3], *legl[3], *legp[3], *legr[3];
    lv_obj_t *center, *extra;
    float poll;
} llm_ui_t;
static llm_ui_t s_llm;

/* Apple-Watch style activity rings: 5-hour, weekly and monthly windows. */
static const uint32_t s_llm_ring_col[3] = { 0xFF375F, 0x30D158, 0x64D2FF };

static void llm_show(lv_obj_t *o, bool show)
{
    if (!o) return;
    if (show) lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

static void llm_apply_active(void)
{
    /* Four tabs: MINI, KIMI, GLM and GPT (the current active set). */
    s_llm.nactive = 0;
    for (int i = 0; i < s_llm.snap.nprov && s_llm.nactive < 4; i++) {
        if (provider_active(&s_llm.snap.prov[i])) {
            s_llm.active[s_llm.nactive++] = i;
        }
    }
    if (s_llm.sel >= s_llm.nactive) s_llm.sel = 0;
}

static void llm_update_tabs(void)
{
    for (int t = 0; t < 4; t++) {
        if (!s_llm.tab[t]) continue;
        if (t < s_llm.nactive) {
            const llm_provider_t *q = &s_llm.snap.prov[s_llm.active[t]];
            label_set(s_llm.tab[t], short_name(q->id));
            lv_obj_clear_flag(s_llm.tab[t], LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_style_text_color(s_llm.tab[t],
                lv_color_hex(t == s_llm.sel ? 0xFFFFFF : 0x777777), 0);
        } else {
            lv_obj_add_flag(s_llm.tab[t], LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (s_llm.underline) {
        if (s_llm.nactive > 0) {
            lv_obj_clear_flag(s_llm.underline, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_x(s_llm.underline, 8 + s_llm.sel * 76);
        } else {
            lv_obj_add_flag(s_llm.underline, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void llm_update_rows(void)
{
    if (!s_llm.title) return;
    const llm_provider_t *q = NULL;
    if (s_llm.snap.valid && s_llm.nactive > 0) q = &s_llm.snap.prov[s_llm.active[s_llm.sel]];

    const char *msg = NULL;
    if (!net_wifi_is_connected()) msg = "连接 Wi-Fi 后查看";
    else if (!s_llm.snap.valid) msg = "正在同步数据...";
    else if (s_llm.nactive <= 0) msg = "无可用服务";

    if (msg) {
        label_set(s_llm.msg, msg);
        llm_show(s_llm.msg, true);
        for (int i = 0; i < 3; i++) {
            llm_show(s_llm.arc[i], false);
            llm_show(s_llm.dot[i], false);
            llm_show(s_llm.legl[i], false);
            llm_show(s_llm.legp[i], false);
            llm_show(s_llm.legr[i], false);
        }
        llm_show(s_llm.center, false);
        llm_show(s_llm.extra, false);
        return;
    }

    llm_show(s_llm.msg, false);
    llm_show(s_llm.center, true);
    label_set(s_llm.center, short_name(q->id));

    /* Pick the three most useful windows: 5-hour, weekly, monthly.
     * Providers without a monthly quota fall back to MCP or booster. */
    int ring_idx[3] = { -1, -1, -1 };
    bool used[LLM_MAX_WINDOWS] = { false };
    const char *pref[3] = { "5h", "weekly", "monthly" };
    for (int r = 0; r < 3; r++) {
        for (int i = 0; i < q->nwin; i++) {
            if (!used[i] && strcmp(q->win[i].id, pref[r]) == 0) {
                ring_idx[r] = i;
                used[i] = true;
                break;
            }
        }
    }
    if (ring_idx[2] < 0) {
        for (int i = 0; i < q->nwin; i++) {
            if (!used[i] && (strcmp(q->win[i].id, "mcp_monthly") == 0 ||
                             strcmp(q->win[i].id, "booster") == 0)) {
                ring_idx[2] = i;
                used[i] = true;
                break;
            }
        }
    }
    for (int r = 0; r < 3; r++) {
        if (ring_idx[r] >= 0) continue;
        for (int i = 0; i < q->nwin; i++) {
            if (!used[i]) {
                ring_idx[r] = i;
                used[i] = true;
                break;
            }
        }
    }

    for (int r = 0; r < 3; r++) {
        bool visible = ring_idx[r] >= 0;
        llm_show(s_llm.arc[r], visible);
        llm_show(s_llm.dot[r], visible);
        llm_show(s_llm.legl[r], visible);
        llm_show(s_llm.legp[r], visible);
        llm_show(s_llm.legr[r], visible);
        if (!visible) continue;

        const llm_window_t *w = &q->win[ring_idx[r]];
        bool has = w->limit > 0.0f && w->pct >= 0.0f;
        float pct = has ? w->pct : 0.0f;
        if (pct > 100.0f) pct = 100.0f;
        if (pct < 0.0f) pct = 0.0f;
        char b[32];
        label_set(s_llm.legl[r], win_label(w->id));
        if (has) {
            int v = (int)(w->pct + 0.5f);
            if (v > 999) v = 999;
            snprintf(b, sizeof(b), "%d%%", v);
        } else {
            snprintf(b, sizeof(b), "--");
        }
        label_set(s_llm.legp[r], b);
        if (w->reset > 0.0f) {
            int sec = (int)(w->reset + 0.5f);
            if (sec < 3600) snprintf(b, sizeof(b), "重置 %d分", sec / 60 + 1);
            else if (sec < 86400) snprintf(b, sizeof(b), "重置 %d时", sec / 3600);
            else snprintf(b, sizeof(b), "重置 %d天", sec / 86400);
        } else {
            snprintf(b, sizeof(b), "重置 --");
        }
        label_set(s_llm.legr[r], b);
        lv_arc_set_value(s_llm.arc[r], (int)(pct + 0.5f));
    }

    /* Any extra quota (booster / MCP) is shown as a compact footer line. */
    char extra[64] = "";
    int shown = 0;
    for (int i = 0; i < q->nwin && shown < 2; i++) {
        if (used[i]) continue;
        const llm_window_t *w = &q->win[i];
        bool has = w->limit > 0.0f && w->pct >= 0.0f;
        char t[24];
        if (has) {
            int v = (int)(w->pct + 0.5f);
            if (v > 999) v = 999;
            snprintf(t, sizeof(t), "%s %d%%", win_label(w->id), v);
        } else {
            snprintf(t, sizeof(t), "%s --", win_label(w->id));
        }
        if (extra[0]) strncat(extra, "  ", sizeof(extra) - strlen(extra) - 1);
        strncat(extra, t, sizeof(extra) - strlen(extra) - 1);
        shown++;
    }
    label_set(s_llm.extra, extra);
    llm_show(s_llm.extra, extra[0] != '\0');
}

static void llm_update_header(void)
{
    if (!s_llm.status) return;
    char b[32];
    if (!net_wifi_is_connected()) {
        snprintf(b, sizeof(b), "离线");
    } else if (!s_llm.snap.valid) {
        snprintf(b, sizeof(b), "同步中");
    } else if (s_llm.snap.error[0]) {
        snprintf(b, sizeof(b), "错误");
    } else if (s_llm.snap.fetched_ms) {
        uint32_t age = (net_uptime_ms() - s_llm.snap.fetched_ms) / 1000UL;
        if (age > 999UL) age = 999UL;
        snprintf(b, sizeof(b), "更新 %lus", (unsigned long)age);
    } else {
        snprintf(b, sizeof(b), "正常");
    }
    label_set(s_llm.status, b);
}

static lv_obj_t *mk_llm_arc(lv_obj_t *scr, int size, uint32_t col)
{
    lv_obj_t *a = lv_arc_create(scr);
    lv_obj_set_size(a, size, size);
    lv_obj_set_style_bg_opa(a, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(a, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(a, 0, LV_PART_MAIN);
    lv_obj_set_style_arc_width(a, 11, LV_PART_MAIN);
    lv_obj_set_style_arc_color(a, lv_color_hex(0x2A2A2A), LV_PART_MAIN);
    lv_obj_set_style_arc_opa(a, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(a, true, LV_PART_MAIN);
    lv_obj_set_style_arc_width(a, 11, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(a, lv_color_hex(col), LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(a, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(a, true, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(a, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_border_width(a, 0, LV_PART_KNOB);
    lv_obj_clear_flag(a, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(a, LV_OBJ_FLAG_CLICKABLE);
    lv_arc_set_range(a, 0, 100);
    lv_arc_set_bg_angles(a, 0, 359);
    lv_arc_set_rotation(a, 270);
    lv_arc_set_value(a, 0);
    return a;
}

static void build_llm(void)
{
    memset(&s_llm, 0, sizeof(s_llm));
    lv_obj_t *scr = lv_scr_act();
    s_llm.title = mk_label(scr, "LLM 用量", &font_ui24, 8, 6, 160, C_FG, LV_TEXT_ALIGN_LEFT);
    s_llm.status = mk_label(scr, "", &font_ui16, 190, 10, 122, C_MUTED, LV_TEXT_ALIGN_RIGHT);
    for (int t = 0; t < 4; t++) {
        s_llm.tab[t] = mk_label(scr, "", &font_ui24, 8 + t * 76, 40, 70, 0x777777, LV_TEXT_ALIGN_LEFT);
    }
    s_llm.underline = mk_obj(scr, 8, 70, 60, 2, C_FG, false);
    s_llm.msg = mk_label(scr, "", &font_ui16, 8, 140, 304, C_MUTED, LV_TEXT_ALIGN_CENTER);

    static const int sizes[3] = { 132, 104, 76 };
    for (int i = 0; i < 3; i++) {
        s_llm.arc[i] = mk_llm_arc(scr, sizes[i], s_llm_ring_col[i]);
        lv_obj_set_pos(s_llm.arc[i], 84 - sizes[i] / 2, 144 - sizes[i] / 2);
    }
    s_llm.center = mk_label(scr, "", &font_ui16, 49, 134, 70, C_FG, LV_TEXT_ALIGN_CENTER);

    static const int ys[3] = { 74, 118, 162 };
    for (int i = 0; i < 3; i++) {
        s_llm.dot[i] = mk_obj(scr, 166, ys[i] + 11, 10, 10, s_llm_ring_col[i], false);
        lv_obj_set_style_radius(s_llm.dot[i], LV_RADIUS_CIRCLE, 0);
        s_llm.legl[i] = mk_label(scr, "", &font_ui16, 180, ys[i] + 5, 70, C_FG, LV_TEXT_ALIGN_LEFT);
        s_llm.legp[i] = mk_label(scr, "", &font_ui24, 252, ys[i], 64, s_llm_ring_col[i], LV_TEXT_ALIGN_RIGHT);
        s_llm.legr[i] = mk_label(scr, "", &font_ui16, 180, ys[i] + 27, 72, C_MUTED, LV_TEXT_ALIGN_LEFT);
    }
    s_llm.extra = mk_label(scr, "", &font_ui16, 166, 214, 148, C_MUTED, LV_TEXT_ALIGN_LEFT);

    llm_data_copy(&s_llm.snap);
    llm_apply_active();
    llm_update_tabs();
    llm_update_rows();
    llm_update_header();
    llm_data_refresh();
}

static void llm_tick(float dt)
{
    if (!s_llm.title) return;
    s_llm.poll += dt;
    if (s_llm.poll >= 0.25f) {
        s_llm.poll = 0;
        llm_snapshot_t old = s_llm.snap;
        llm_data_copy(&s_llm.snap);
        int oldn = s_llm.nactive;
        int oldsel = s_llm.sel;
        llm_apply_active();
        if (oldn != s_llm.nactive || oldsel != s_llm.sel ||
            old.prov[0].status != s_llm.snap.prov[0].status) {
            llm_update_tabs();
        }
        llm_update_rows();
    }
    llm_update_header();
}

/* --------------------------------------------------------------- Wi-Fi */
typedef enum { WM_LIST = 0, WM_PASS, WM_CONN, WM_STATUS } wmode_t;

static const char CHARSET[] =
    "abcdefghijklmnopqrstuvwxyz0123456789-_@#$%&*!?+=/.,:;~^()[]{}ABCDEFGHIJKLMNOPQRSTUVWXYZ ";
#define MAX_PASS 63
#define WIFI_ROWS 6

typedef struct {
    wmode_t mode;
    int sel;
    int top;
    char target[33];
    bool secure;
    char pass[MAX_PASS + 1];
    int pass_len;
    int char_idx;
    float conn_t;
    bool failed;
    char notice[32];
    ui_page_t back;
    lv_obj_t *title, *state, *hint, *msg;
    lv_obj_t *row[WIFI_ROWS], *rowl[WIFI_ROWS], *rowr[WIFI_ROWS];
    lv_obj_t *char_label, *pass_label, *conn_label;
    lv_obj_t *status_lbl[5];
} wifi_ui_t;
static wifi_ui_t s_wifi;

static void wifi_clear_state(void)
{
    ui_page_t back = s_wifi.back;
    memset(&s_wifi, 0, sizeof(s_wifi));
    s_wifi.back = back;
    s_wifi.mode = WM_LIST;
    s_wifi.sel = 0;
    s_wifi.top = 0;
    s_wifi.secure = true;
}

static int wifi_items(void)
{
    return 2 + net_wifi_scan_count();
}

static void wifi_clamp(void)
{
    int items = wifi_items();
    if (s_wifi.sel < 0) s_wifi.sel = 0;
    if (s_wifi.sel >= items) s_wifi.sel = items - 1;
    if (s_wifi.sel < s_wifi.top) s_wifi.top = s_wifi.sel;
    if (s_wifi.sel >= s_wifi.top + WIFI_ROWS) s_wifi.top = s_wifi.sel - WIFI_ROWS + 1;
    if (s_wifi.top < 0) s_wifi.top = 0;
}

static const char *wifi_state_text(void)
{
    if (net_wifi_scan_running()) return "扫描中";
    if (net_wifi_is_connected()) return "已连接";
    if (net_wifi_state() == NET_WIFI_CONNECTING) return "连接中";
    return "未连接";
}

static void wifi_update_list(void)
{
    if (s_wifi.mode != WM_LIST) return;
    wifi_clamp();
    int items = wifi_items();
    for (int r = 0; r < WIFI_ROWS; r++) {
        int item = s_wifi.top + r;
        if (item >= items) {
            lv_obj_add_flag(s_wifi.row[r], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_clear_flag(s_wifi.row[r], LV_OBJ_FLAG_HIDDEN);
        bool selected = (item == s_wifi.sel);
        char lt[40] = "";
        char rt[40] = "";
        if (item == 0) {
            snprintf(lt, sizeof(lt), "状态");
            snprintf(rt, sizeof(rt), "%s", net_wifi_is_connected() ? "已连接" : "未连接");
        } else if (item <= net_wifi_scan_count()) {
            int i = item - 1;
            const char *ssid = net_wifi_scan_ssid(i);
            snprintf(lt, sizeof(lt), "%.20s", ssid);
            snprintf(rt, sizeof(rt), "%s %d", net_wifi_scan_secure(i) ? "加密" : "开放", net_wifi_scan_rssi(i));
        } else {
            snprintf(lt, sizeof(lt), "重新扫描");
        }
        label_set(s_wifi.rowl[r], lt);
        label_set(s_wifi.rowr[r], rt);
        row_style(s_wifi.row[r], s_wifi.rowl[r], s_wifi.rowr[r], selected);
    }
}

static void wifi_update_status(void)
{
    if (s_wifi.mode != WM_STATUS) return;
    const char *ssid = net_wifi_is_connected() ? net_wifi_ssid() : "";
    const char *ip = net_wifi_is_connected() ? net_wifi_ip() : "";
    char b[64];
    if (s_wifi.status_lbl[0]) {
        snprintf(b, sizeof(b), "SSID: %.22s", ssid[0] ? ssid : "-");
        label_set(s_wifi.status_lbl[0], b);
        snprintf(b, sizeof(b), "IP: %.22s", ip[0] ? ip : "-");
        label_set(s_wifi.status_lbl[1], b);
        if (net_wifi_is_connected()) snprintf(b, sizeof(b), "信号: %d dBm", net_wifi_rssi());
        else snprintf(b, sizeof(b), "信号: -");
        label_set(s_wifi.status_lbl[2], b);
        label_set(s_wifi.status_lbl[3], net_ntp_synced() ? "NTP: 已同步" : "NTP: 未同步");
        snprintf(b, sizeof(b), "已保存: %.22s", net_wifi_has_saved() ? net_wifi_saved_ssid() : "无");
        label_set(s_wifi.status_lbl[4], b);
    }
}

static void wifi_update_header(void)
{
    if (!s_wifi.title) return;
    const char *st = wifi_state_text();
    if (s_wifi.mode == WM_PASS || s_wifi.mode == WM_CONN) st = s_wifi.target;
    else if (s_wifi.mode == WM_STATUS) st = net_wifi_is_connected() ? "已连接" : "未连接";
    label_set(s_wifi.state, st);
}

static void build_wifi_list(void)
{
    lv_obj_t *scr = lv_scr_act();
    s_wifi.title = mk_label(scr, "无线网络", &font_ui24, 8, 6, 160, C_FG, LV_TEXT_ALIGN_LEFT);
    s_wifi.state = mk_label(scr, "", &font_ui16, 180, 10, 132, C_MUTED, LV_TEXT_ALIGN_RIGHT);
    for (int r = 0; r < WIFI_ROWS; r++) {
        lv_obj_t *row = mk_row(scr, 40 + r * 28);
        s_wifi.row[r] = row;
        s_wifi.rowl[r] = mk_label(row, "", &font_ui16, 6, 3, 180, C_FG, LV_TEXT_ALIGN_LEFT);
        s_wifi.rowr[r] = mk_label(row, "", &font_ui16, 190, 3, 112, C_MUTED, LV_TEXT_ALIGN_RIGHT);
    }
    s_wifi.hint = mk_label(scr, "旋转选择 · OK 打开 · 长按OK重扫", &font_ui16, 8, 214, 304, C_MUTED, LV_TEXT_ALIGN_CENTER);
    wifi_update_list();
    wifi_update_header();
}

static void build_wifi_pass(void)
{
    lv_obj_t *scr = lv_scr_act();
    s_wifi.title = mk_label(scr, "无线网络", &font_ui24, 8, 6, 160, C_FG, LV_TEXT_ALIGN_LEFT);
    s_wifi.state = mk_label(scr, s_wifi.target, &font_ui16, 180, 10, 132, C_MUTED, LV_TEXT_ALIGN_RIGHT);
    mk_label(scr, "输入密码", &font_ui16, 8, 44, 304, C_MUTED, LV_TEXT_ALIGN_CENTER);
    s_wifi.char_label = mk_label(scr, "", &font_ui24, 100, 68, 120, C_FG, LV_TEXT_ALIGN_CENTER);
    char b[2] = { CHARSET[s_wifi.char_idx % ((int)sizeof(CHARSET) - 1)], 0 };
    label_set(s_wifi.char_label, b);
    s_wifi.pass_label = mk_label(scr, "", &font_ui16, 8, 112, 304, C_FG, LV_TEXT_ALIGN_CENTER);
    s_wifi.msg = mk_label(scr, "", &font_ui16, 8, 140, 304, C_MUTED, LV_TEXT_ALIGN_CENTER);
    mk_label(scr, "旋转选字符 · OK 添加 · 长按OK连接", &font_ui16, 8, 196, 304, C_MUTED, LV_TEXT_ALIGN_CENTER);
    mk_label(scr, "K0 删除/返回", &font_ui16, 8, 218, 304, C_MUTED, LV_TEXT_ALIGN_CENTER);
    wifi_update_header();
}

static void build_wifi_conn(void)
{
    lv_obj_t *scr = lv_scr_act();
    s_wifi.title = mk_label(scr, "无线网络", &font_ui24, 8, 6, 160, C_FG, LV_TEXT_ALIGN_LEFT);
    s_wifi.state = mk_label(scr, s_wifi.target, &font_ui16, 180, 10, 132, C_MUTED, LV_TEXT_ALIGN_RIGHT);
    if (s_wifi.failed) {
        mk_label(scr, "连接失败", &font_ui24, 8, 70, 304, C_FG, LV_TEXT_ALIGN_CENTER);
        mk_label(scr, "OK 重试", &font_ui16, 8, 150, 304, C_MUTED, LV_TEXT_ALIGN_CENTER);
        mk_label(scr, "K0 取消", &font_ui16, 8, 180, 304, C_MUTED, LV_TEXT_ALIGN_CENTER);
    } else {
        mk_label(scr, "连接中...", &font_ui24, 8, 70, 304, C_FG, LV_TEXT_ALIGN_CENTER);
        s_wifi.conn_label = mk_label(scr, s_wifi.target, &font_ui16, 8, 120, 304, C_MUTED, LV_TEXT_ALIGN_CENTER);
        mk_label(scr, "K0 取消", &font_ui16, 8, 180, 304, C_MUTED, LV_TEXT_ALIGN_CENTER);
    }
    wifi_update_header();
}

static void build_wifi_status(void)
{
    lv_obj_t *scr = lv_scr_act();
    s_wifi.title = mk_label(scr, "无线网络", &font_ui24, 8, 6, 160, C_FG, LV_TEXT_ALIGN_LEFT);
    s_wifi.state = mk_label(scr, "", &font_ui16, 180, 10, 132, C_MUTED, LV_TEXT_ALIGN_RIGHT);
    for (int i = 0; i < 5; i++) {
        s_wifi.status_lbl[i] = mk_label(scr, "", &font_ui16, 10, 50 + i * 28, 300, C_FG, LV_TEXT_ALIGN_LEFT);
    }
    mk_label(scr, "OK 重连 · 长按OK遗忘 · K0 返回", &font_ui16, 8, 214, 304, C_MUTED, LV_TEXT_ALIGN_CENTER);
    wifi_update_status();
    wifi_update_header();
}

static void build_wifi(void)
{
    /* pointers belong to the page that was just cleared */
    s_wifi.title = s_wifi.state = s_wifi.hint = s_wifi.msg = NULL;
    s_wifi.char_label = s_wifi.pass_label = s_wifi.conn_label = NULL;
    for (int i = 0; i < WIFI_ROWS; i++) s_wifi.row[i] = s_wifi.rowl[i] = s_wifi.rowr[i] = NULL;
    for (int i = 0; i < 5; i++) s_wifi.status_lbl[i] = NULL;
    switch (s_wifi.mode) {
    case WM_LIST: build_wifi_list(); break;
    case WM_PASS: build_wifi_pass(); break;
    case WM_CONN: build_wifi_conn(); break;
    case WM_STATUS: build_wifi_status(); break;
    }
}

static void wifi_update_pass(void)
{
    if (s_wifi.mode != WM_PASS) return;
    int n = (int)strlen(CHARSET);
    int idx = s_wifi.char_idx % n;
    char b[2] = { CHARSET[idx], 0 };
    label_set(s_wifi.char_label, b);
    char disp[32];
    if (s_wifi.pass_len == 0) {
        snprintf(disp, sizeof(disp), "(空)");
    } else {
        int start = s_wifi.pass_len > 28 ? s_wifi.pass_len - 28 : 0;
        snprintf(disp, sizeof(disp), "%.*s", s_wifi.pass_len - start, s_wifi.pass + start);
    }
    label_set(s_wifi.pass_label, disp);
    label_set(s_wifi.msg, s_wifi.notice);
}

static void wifi_start_connect(void)
{
    s_wifi.mode = WM_CONN;
    s_wifi.conn_t = 0.0f;
    s_wifi.failed = false;
    s_wifi.notice[0] = '\0';
    net_wifi_connect(s_wifi.target, s_wifi.pass);
}

static void wifi_update(void)
{
    if (s_page != UI_PAGE_WIFI) return;
    wifi_update_header();
    if (s_wifi.mode == WM_LIST) {
        wifi_update_list();
        return;
    }
    if (s_wifi.mode == WM_PASS) {
        wifi_update_pass();
        return;
    }
    if (s_wifi.mode == WM_CONN) {
        s_wifi.conn_t += 0.02f;
        if (net_wifi_is_connected() && strcmp(net_wifi_ssid(), s_wifi.target) == 0) {
            s_wifi.mode = WM_STATUS;
            s_wifi.failed = false;
            memset(&s_wifi.conn_label, 0, 0);
            lv_obj_clean(lv_scr_act());
            lv_obj_set_style_bg_color(lv_scr_act(), lv_color_black(), 0);
            build_wifi();
            /* build_wifi_status creates labels; re-create dim layer */
            finish_page();
            return;
        }
        if (!s_wifi.failed &&
            (net_wifi_state() == NET_WIFI_FAILED || s_wifi.conn_t > 35.0f)) {
            s_wifi.failed = true;
            s_wifi.mode = WM_CONN;
            lv_obj_clean(lv_scr_act());
            lv_obj_set_style_bg_color(lv_scr_act(), lv_color_black(), 0);
            build_wifi();
            finish_page();
        }
        return;
    }
    if (s_wifi.mode == WM_STATUS) wifi_update_status();
}

/* --------------------------------------------------------------- settings */
#define SETTINGS_ROWS 5

typedef struct {
    int sel;
    int confirm;
    int choice;
    char notice[32];
    lv_obj_t *title, *hint;
    lv_obj_t *row[SETTINGS_ROWS], *rowl[SETTINGS_ROWS], *rowr[SETTINGS_ROWS];
    lv_obj_t *drow[3], *drowl[3], *drowr[3];
} settings_ui_t;
static settings_ui_t s_settings;

static const char *onoff(int v) { return v ? "开" : "关"; }

static const char *sleep_text(int v)
{
    if (v == 15) return "15秒";
    if (v == 30) return "30秒";
    if (v == 60) return "60秒";
    return "从不";
}

static const char *motion_text(int v)
{
    if (v == 50) return "慢";
    if (v == 150) return "快";
    return "正常";
}

static void settings_update(void)
{
    if (s_page != UI_PAGE_SETTINGS || !s_settings.title) return;
    const char *vals[SETTINGS_ROWS] = {
        "", net_wifi_is_connected() ? "已连接" : "未连接",
        ui_get_city_name(), "进入", ">"
    };
    char bb[16];
    snprintf(bb, sizeof(bb), "%d%%", s_prefs.brightness);
    vals[0] = bb;
    for (int i = 0; i < SETTINGS_ROWS; i++) {
        if (!s_settings.rowl[i]) continue;
        const char *names[SETTINGS_ROWS] = { "亮度", "无线网络", "城市", "显示", "重置" };
        label_set(s_settings.rowl[i], names[i]);
        label_set(s_settings.rowr[i], vals[i]);
        row_style(s_settings.row[i], s_settings.rowl[i], s_settings.rowr[i], i == s_settings.sel);
    }
    label_set(s_settings.hint, s_settings.notice[0] ? s_settings.notice : "旋转选择 · OK 切换/打开");
}

static void display_update(void)
{
    if (s_page != UI_PAGE_DISPLAY || !s_settings.title) return;
    const char *names[3] = { "反色", "自动休眠", "动效" };
    const char *vals[3] = { onoff(s_prefs.invert), sleep_text(s_prefs.autosleep), motion_text(s_prefs.motion) };
    for (int i = 0; i < 3; i++) {
        if (!s_settings.drowl[i]) continue;
        label_set(s_settings.drowl[i], names[i]);
        label_set(s_settings.drowr[i], vals[i]);
        row_style(s_settings.drow[i], s_settings.drowl[i], s_settings.drowr[i], i == s_settings.sel);
    }
}

static void build_settings_modal(void)
{
    lv_obj_t *scr = lv_scr_act();
    lv_obj_t *panel = mk_obj(scr, 35, 70, 250, 100, 0x141414, false);
    lv_obj_set_style_radius(panel, 8, 0);
    lv_obj_set_style_border_width(panel, 2, 0);
    lv_obj_set_style_border_color(panel, lv_color_hex(0xFFFFFF), 0);
    mk_label(panel, "恢复默认设置？", &font_ui24, 0, 18, 250, C_FG, LV_TEXT_ALIGN_CENTER);
    lv_obj_t *c = mk_obj(panel, 20, 60, 90, 30, s_settings.choice == 0 ? 0xFFFFFF : 0x242424, false);
    lv_obj_t *r = mk_obj(panel, 140, 60, 90, 30, s_settings.choice == 1 ? 0xFFFFFF : 0x242424, false);
    lv_obj_t *cl = mk_label(c, "取消", &font_ui16, 0, 5, 90,
                            s_settings.choice == 0 ? 0x000000 : 0xFFFFFF, LV_TEXT_ALIGN_CENTER);
    lv_obj_t *rl = mk_label(r, "重置", &font_ui16, 0, 5, 90,
                            s_settings.choice == 1 ? 0x000000 : 0xFFFFFF, LV_TEXT_ALIGN_CENTER);
    (void)cl; (void)rl;
}

static void build_settings(void)
{
    lv_obj_t *scr = lv_scr_act();
    s_settings.title = mk_label(scr, "设置", &font_ui24, 8, 6, 160, C_FG, LV_TEXT_ALIGN_LEFT);
    s_settings.hint = mk_label(scr, "", &font_ui16, 8, 216, 304, C_MUTED, LV_TEXT_ALIGN_CENTER);
    for (int i = 0; i < SETTINGS_ROWS; i++) {
        s_settings.row[i] = mk_row(scr, 44 + i * 32);
        s_settings.rowl[i] = mk_label(s_settings.row[i], "", &font_ui16, 6, 3, 180, C_FG, LV_TEXT_ALIGN_LEFT);
        s_settings.rowr[i] = mk_label(s_settings.row[i], "", &font_ui16, 190, 3, 112, C_MUTED, LV_TEXT_ALIGN_RIGHT);
    }
    settings_update();
    if (s_settings.confirm) build_settings_modal();
}

static void build_display(void)
{
    lv_obj_t *scr = lv_scr_act();
    s_settings.title = mk_label(scr, "显示", &font_ui24, 8, 6, 160, C_FG, LV_TEXT_ALIGN_LEFT);
    s_settings.hint = mk_label(scr, "旋转选择 · OK 切换", &font_ui16, 8, 216, 304, C_MUTED, LV_TEXT_ALIGN_CENTER);
    for (int i = 0; i < 3; i++) {
        s_settings.drow[i] = mk_row(scr, 40 + i * 28);
        s_settings.drowl[i] = mk_label(s_settings.drow[i], "", &font_ui16, 6, 3, 180, C_FG, LV_TEXT_ALIGN_LEFT);
        s_settings.drowr[i] = mk_label(s_settings.drow[i], "", &font_ui16, 190, 3, 112, C_MUTED, LV_TEXT_ALIGN_RIGHT);
    }
    display_update();
}

/* --------------------------------------------------------------- about */
static void build_about(void)
{
    lv_obj_t *scr = lv_scr_act();
    mk_label(scr, "关于", &font_ui24, 8, 6, 160, C_FG, LV_TEXT_ALIGN_LEFT);
    mk_label(scr, "ESP32 UI", &font_ui24, 10, 46, 300, C_FG, LV_TEXT_ALIGN_LEFT);
    mk_label(scr, "版本 2.0 · LVGL 8.4", &font_ui16, 10, 82, 300, C_MUTED, LV_TEXT_ALIGN_LEFT);
    mk_label(scr, "ST7789 320×240", &font_ui16, 10, 106, 300, C_FG, LV_TEXT_ALIGN_LEFT);
    mk_label(scr, "中文字体: Noto Sans SC · 4bpp", &font_ui16, 10, 130, 300, C_FG, LV_TEXT_ALIGN_LEFT);
    mk_label(scr, "功能: 时钟 / LLM / 无线网络", &font_ui16, 10, 154, 300, C_FG, LV_TEXT_ALIGN_LEFT);
    mk_label(scr, "设置: 亮度 / 反色 / 自动休眠", &font_ui16, 10, 178, 300, C_MUTED, LV_TEXT_ALIGN_LEFT);
    mk_label(scr, "长按 K0 返回主页", &font_ui16, 8, 216, 304, C_MUTED, LV_TEXT_ALIGN_CENTER);
}

/* --------------------------------------------------------------- input */
static void wifi_list_commit(void)
{
    int count = net_wifi_scan_count();
    if (s_wifi.sel == 0) {
        s_wifi.mode = WM_STATUS;
        render_page(UI_PAGE_WIFI);
    } else if (s_wifi.sel <= count) {
        int i = s_wifi.sel - 1;
        const char *ssid = net_wifi_scan_ssid(i);
        snprintf(s_wifi.target, sizeof(s_wifi.target), "%s", ssid);
        s_wifi.secure = net_wifi_scan_secure(i);
        s_wifi.pass[0] = '\0';
        s_wifi.pass_len = 0;
        s_wifi.char_idx = 0;
        s_wifi.notice[0] = '\0';
        if (s_wifi.secure) {
            if (net_wifi_has_saved() && strcmp(net_wifi_saved_ssid(), ssid) == 0) {
                snprintf(s_wifi.pass, sizeof(s_wifi.pass), "%s", net_wifi_saved_pass());
                s_wifi.pass_len = (int)strlen(s_wifi.pass);
            }
            s_wifi.mode = WM_PASS;
        } else {
            wifi_start_connect();
        }
        render_page(UI_PAGE_WIFI);
    } else {
        s_wifi.sel = 0;
        s_wifi.top = 0;
        net_wifi_scan_start();
    }
}

static void wifi_key(ui_key_t key, ui_key_kind_t kind)
{
    if (s_wifi.mode == WM_LIST) {
        if (key == UI_KEY_PREV || key == UI_KEY_NEXT) {
            s_wifi.sel += (key == UI_KEY_PREV) ? -1 : 1;
            wifi_clamp();
            wifi_update_list();
        } else if (key == UI_KEY_OK) {
            if (kind == UI_LONG) {
                s_wifi.sel = 0;
                s_wifi.top = 0;
                net_wifi_scan_start();
                wifi_update_list();
            } else {
                wifi_list_commit();
            }
        } else if (key == UI_KEY_BACK && kind == UI_PRESS) {
            ui_open_page(s_wifi.back);
        }
        return;
    }

    if (s_wifi.mode == WM_PASS) {
        int n = (int)strlen(CHARSET);
        if (key == UI_KEY_PREV || key == UI_KEY_NEXT) {
            s_wifi.char_idx = (s_wifi.char_idx + (key == UI_KEY_PREV ? -1 : 1) + n) % n;
            s_wifi.notice[0] = '\0';
            wifi_update_pass();
        } else if (key == UI_KEY_OK) {
            if (kind == UI_LONG) {
                if (s_wifi.pass_len > 0) {
                    wifi_start_connect();
                    render_page(UI_PAGE_WIFI);
                } else {
                    snprintf(s_wifi.notice, sizeof(s_wifi.notice), "密码为空");
                    wifi_update_pass();
                }
            } else if (s_wifi.pass_len < MAX_PASS) {
                s_wifi.pass[s_wifi.pass_len++] = CHARSET[s_wifi.char_idx % n];
                s_wifi.pass[s_wifi.pass_len] = '\0';
                s_wifi.notice[0] = '\0';
                wifi_update_pass();
            }
        } else if (key == UI_KEY_BACK && kind == UI_PRESS) {
            if (s_wifi.pass_len > 0) {
                s_wifi.pass[--s_wifi.pass_len] = '\0';
                s_wifi.notice[0] = '\0';
                wifi_update_pass();
            } else {
                s_wifi.mode = WM_LIST;
                render_page(UI_PAGE_WIFI);
            }
        }
        return;
    }

    if (s_wifi.mode == WM_CONN) {
        if (key == UI_KEY_BACK && kind == UI_PRESS) {
            net_wifi_disconnect();
            s_wifi.mode = WM_LIST;
            s_wifi.failed = false;
            render_page(UI_PAGE_WIFI);
        } else if (s_wifi.failed && key == UI_KEY_OK && kind == UI_PRESS) {
            wifi_start_connect();
            render_page(UI_PAGE_WIFI);
        }
        return;
    }

    if (s_wifi.mode == WM_STATUS) {
        if (key == UI_KEY_OK) {
            if (kind == UI_LONG) {
                net_wifi_forget();
                s_wifi.mode = WM_LIST;
                s_wifi.sel = 0;
                s_wifi.top = 0;
                net_wifi_scan_start();
                render_page(UI_PAGE_WIFI);
            } else if (kind == UI_PRESS) {
                if (net_wifi_has_saved()) {
                    s_wifi.mode = WM_CONN;
                    s_wifi.conn_t = 0.0f;
                    s_wifi.failed = false;
                    net_wifi_reconnect();
                    render_page(UI_PAGE_WIFI);
                }
            }
        } else if (key == UI_KEY_BACK && kind == UI_PRESS) {
            s_wifi.mode = WM_LIST;
            render_page(UI_PAGE_WIFI);
        }
    }
}

static void settings_key(ui_key_t key, ui_key_kind_t kind)
{
    if (s_settings.confirm) {
        if (key == UI_KEY_PREV || key == UI_KEY_NEXT) {
            s_settings.choice = !s_settings.choice;
            render_page(UI_PAGE_SETTINGS);
        } else if (key == UI_KEY_OK && kind == UI_PRESS) {
            if (s_settings.choice == 1) {
                prefs_default();
                prefs_save();
                apply_dim();
                net_weather_set_location(ui_get_city_lat(), ui_get_city_lon());
                snprintf(s_settings.notice, sizeof(s_settings.notice), "已恢复默认设置");
            } else {
                s_settings.notice[0] = '\0';
            }
            s_settings.confirm = 0;
            render_page(UI_PAGE_SETTINGS);
        } else if (key == UI_KEY_BACK) {
            s_settings.confirm = 0;
            render_page(UI_PAGE_SETTINGS);
        }
        return;
    }
    if (key == UI_KEY_PREV || key == UI_KEY_NEXT) {
        s_settings.sel += (key == UI_KEY_PREV) ? -1 : 1;
        if (s_settings.sel < 0) s_settings.sel = SETTINGS_ROWS - 1;
        if (s_settings.sel >= SETTINGS_ROWS) s_settings.sel = 0;
        settings_update();
    } else if (key == UI_KEY_OK && kind == UI_PRESS) {
        switch (s_settings.sel) {
        case 0:
            s_prefs.brightness += 10;
            if (s_prefs.brightness > 100) s_prefs.brightness = 10;
            prefs_save(); apply_dim(); settings_update(); break;
        case 1:
            ui_wifi_open(UI_PAGE_SETTINGS); break;
        case 2:
            s_prefs.city = (s_prefs.city + 1) % CITY_COUNT;
            prefs_save();
            net_weather_set_location(ui_get_city_lat(), ui_get_city_lon());
            settings_update(); break;
        case 3:
            s_settings.sel = 0;
            ui_open_page(UI_PAGE_DISPLAY); break;
        case 4:
            s_settings.confirm = 1; s_settings.choice = 0;
            render_page(UI_PAGE_SETTINGS); break;
        }
    }
}

static void display_key(ui_key_t key, ui_key_kind_t kind)
{
    if (key == UI_KEY_PREV || key == UI_KEY_NEXT) {
        s_settings.sel += (key == UI_KEY_PREV) ? -1 : 1;
        if (s_settings.sel < 0) s_settings.sel = 2;
        if (s_settings.sel > 2) s_settings.sel = 0;
        display_update();
    } else if (key == UI_KEY_OK && kind == UI_PRESS) {
        if (s_settings.sel == 0) {
            s_prefs.invert = !s_prefs.invert;
        } else if (s_settings.sel == 1) {
            if (s_prefs.autosleep == 0) s_prefs.autosleep = 15;
            else if (s_prefs.autosleep == 15) s_prefs.autosleep = 30;
            else if (s_prefs.autosleep == 30) s_prefs.autosleep = 60;
            else s_prefs.autosleep = 0;
        } else {
            if (s_prefs.motion == 100) s_prefs.motion = 50;
            else if (s_prefs.motion == 50) s_prefs.motion = 150;
            else s_prefs.motion = 100;
        }
        prefs_save();
        display_update();
    }
}

void ui_key(ui_key_t key, ui_key_kind_t kind)
{
    if (s_page == UI_PAGE_SETTINGS && s_settings.confirm) {
        if (key == UI_KEY_BACK && kind == UI_LONG) {
            s_settings.confirm = 0;
            render_page(UI_PAGE_SETTINGS);
        } else {
            settings_key(key, kind);
        }
        return;
    }
    if (key == UI_KEY_BACK && kind == UI_LONG) {
        if (s_page != UI_PAGE_HOME) ui_open_page(UI_PAGE_HOME);
        return;
    }
    switch (s_page) {
    case UI_PAGE_HOME:
        if (key == UI_KEY_PREV || key == UI_KEY_NEXT) {
            s_home.sel += (key == UI_KEY_PREV) ? -1 : 1;
            if (s_home.sel < 0) s_home.sel = 3;
            if (s_home.sel > 3) s_home.sel = 0;
            home_sel_style();
        } else if (key == UI_KEY_OK && kind == UI_PRESS) {
            ui_page_t p = UI_PAGE_CLOCK;
            if (s_home.sel == 1) p = UI_PAGE_LLM;
            else if (s_home.sel == 2) p = UI_PAGE_SETTINGS;
            else if (s_home.sel == 3) p = UI_PAGE_ABOUT;
            ui_open_page(p);
        }
        break;
    case UI_PAGE_CLOCK:
        if (key == UI_KEY_PREV || key == UI_KEY_NEXT) {
            /* Encoder on the weather/clock page rotates through the same
               city list as Settings; the choice is persisted immediately. */
            s_prefs.city += (key == UI_KEY_NEXT) ? 1 : -1;
            if (s_prefs.city < 0) s_prefs.city = CITY_COUNT - 1;
            if (s_prefs.city >= CITY_COUNT) s_prefs.city = 0;
            prefs_save();
            net_weather_set_location(ui_get_city_lat(), ui_get_city_lon());
            clock_update_weather();
        } else if (key == UI_KEY_BACK && kind == UI_PRESS) {
            /* K0 short press: quick switch Clock <-> LLM */
            ui_open_page(UI_PAGE_LLM);
        }
        break;
    case UI_PAGE_LLM:
        if (key == UI_KEY_PREV || key == UI_KEY_NEXT) {
            if (s_llm.nactive > 0) {
                s_llm.sel += (key == UI_KEY_PREV) ? -1 : 1;
                if (s_llm.sel < 0) s_llm.sel = s_llm.nactive - 1;
                if (s_llm.sel >= s_llm.nactive) s_llm.sel = 0;
                llm_update_tabs(); llm_update_rows();
            }
        } else if (key == UI_KEY_OK && kind == UI_PRESS) {
            llm_data_refresh();
        } else if (key == UI_KEY_BACK && kind == UI_PRESS) {
            /* K0 short press: quick switch back to Clock;
               long K0 remains the global return-to-Home shortcut. */
            ui_open_page(UI_PAGE_CLOCK);
        }
        break;
    case UI_PAGE_WIFI:
        wifi_key(key, kind);
        break;
    case UI_PAGE_SETTINGS:
        if (key == UI_KEY_BACK && kind == UI_PRESS) { ui_open_page(UI_PAGE_HOME); break; }
        settings_key(key, kind);
        break;
    case UI_PAGE_DISPLAY:
        if (key == UI_KEY_BACK && kind == UI_PRESS) { ui_open_page(UI_PAGE_SETTINGS); break; }
        display_key(key, kind);
        break;
    case UI_PAGE_ABOUT:
        if (key == UI_KEY_BACK && kind == UI_PRESS) ui_open_page(UI_PAGE_HOME);
        break;
    default: break;
    }
}

/* --------------------------------------------------------------- page mgmt */
static void render_page(ui_page_t page)
{
    s_page = page;
    clear_page();
    switch (page) {
    case UI_PAGE_HOME: build_home(); break;
    case UI_PAGE_CLOCK: build_clock(); break;
    case UI_PAGE_LLM: build_llm(); break;
    case UI_PAGE_WIFI: build_wifi(); break;
    case UI_PAGE_SETTINGS:
        s_settings.title = NULL;
        s_settings.hint = NULL;
        for (int i = 0; i < SETTINGS_ROWS; i++) { s_settings.row[i] = s_settings.rowl[i] = s_settings.rowr[i] = NULL; }
        build_settings(); break;
    case UI_PAGE_DISPLAY:
        s_settings.title = NULL;
        s_settings.hint = NULL;
        for (int i = 0; i < 3; i++) { s_settings.drow[i] = s_settings.drowl[i] = s_settings.drowr[i] = NULL; }
        build_display(); break;
    case UI_PAGE_ABOUT: build_about(); break;
    }
    finish_page();
}

void ui_open_page(ui_page_t page)
{
    switch (page) {
    case UI_PAGE_HOME:
        s_home.sel = 0; break;
    case UI_PAGE_CLOCK:
        break;
    case UI_PAGE_LLM:
        s_llm.sel = 0; break;
    case UI_PAGE_WIFI:
        wifi_clear_state();
        s_wifi.back = UI_PAGE_HOME;
        break;
    case UI_PAGE_SETTINGS:
        s_settings.sel = 0; s_settings.confirm = 0; s_settings.notice[0] = '\0'; break;
    case UI_PAGE_DISPLAY:
        s_settings.sel = 0; break;
    case UI_PAGE_ABOUT:
        break;
    }
    render_page(page);
    if (page == UI_PAGE_WIFI) net_wifi_scan_start();
}

void ui_wifi_open(ui_page_t back)
{
    wifi_clear_state();
    s_wifi.back = back;
    render_page(UI_PAGE_WIFI);
    net_wifi_scan_start();
}

void ui_open_named(const char *name)
{
    if (!strcmp(name, "home")) ui_open_page(UI_PAGE_HOME);
    else if (!strcmp(name, "clock")) ui_open_page(UI_PAGE_CLOCK);
    else if (!strcmp(name, "llm")) ui_open_page(UI_PAGE_LLM);
    else if (!strcmp(name, "wifi")) ui_wifi_open(UI_PAGE_HOME);
    else if (!strcmp(name, "settings")) ui_open_page(UI_PAGE_SETTINGS);
    else if (!strcmp(name, "display")) ui_open_page(UI_PAGE_DISPLAY);
    else if (!strcmp(name, "about")) ui_open_page(UI_PAGE_ABOUT);
}

const char *ui_page_name(void)
{
    switch (s_page) {
    case UI_PAGE_HOME: return "home";
    case UI_PAGE_CLOCK: return "clock";
    case UI_PAGE_LLM: return "llm";
    case UI_PAGE_WIFI: return "wifi";
    case UI_PAGE_SETTINGS: return "settings";
    case UI_PAGE_DISPLAY: return "display";
    case UI_PAGE_ABOUT: return "about";
    }
    return "?";
}

void ui_init(void)
{
    prefs_load();
    net_weather_set_location(ui_get_city_lat(), ui_get_city_lon());
    s_last_ms = millis();
    lv_obj_set_style_bg_color(lv_scr_act(), lv_color_black(), 0);
    lv_obj_set_style_bg_opa(lv_scr_act(), LV_OPA_COVER, 0);
}

void ui_tick(void)
{
    uint32_t now = millis();
    float dt = (now - s_last_ms) / 1000.0f;
    s_last_ms = now;
    if (dt > 0.1f) dt = 0.1f;
    switch (s_page) {
    case UI_PAGE_HOME: home_update_time(); break;
    case UI_PAGE_CLOCK: clock_tick(dt); break;
    case UI_PAGE_LLM: llm_tick(dt); break;
    case UI_PAGE_WIFI: wifi_update(); break;
    case UI_PAGE_SETTINGS: settings_update(); break;
    case UI_PAGE_DISPLAY: display_update(); break;
    default: break;
    }
}
