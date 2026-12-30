#ifndef WEATHER_ICONS_H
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
