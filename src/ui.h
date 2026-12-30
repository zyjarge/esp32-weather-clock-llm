#ifndef ESP32_UI_LVGL_UI_H
#define ESP32_UI_LVGL_UI_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    UI_PAGE_HOME = 0,
    UI_PAGE_CLOCK,
    UI_PAGE_LLM,
    UI_PAGE_WIFI,
    UI_PAGE_SETTINGS,
    UI_PAGE_DISPLAY,
    UI_PAGE_ABOUT,
} ui_page_t;

typedef enum {
    UI_KEY_PREV = 0,
    UI_KEY_NEXT,
    UI_KEY_OK,
    UI_KEY_BACK,
} ui_key_t;

typedef enum {
    UI_PRESS = 0,
    UI_LONG,
} ui_key_kind_t;

void ui_init(void);
void ui_tick(void);
void ui_key(ui_key_t key, ui_key_kind_t kind);
void ui_open_page(ui_page_t page);
void ui_wifi_open(ui_page_t back);
void ui_open_named(const char *name);
const char *ui_page_name(void);

bool ui_get_invert(void);
int  ui_get_autosleep(void);
int  ui_get_brightness(void);
int  ui_get_city(void);
const char *ui_get_city_name(void);
float ui_get_city_lat(void);
float ui_get_city_lon(void);

#ifdef __cplusplus
}
#endif

#endif
