#ifndef ESP32_UI_NET_H
#define ESP32_UI_NET_H

#include <stdbool.h>
#include <stdint.h>


#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint16_t year;
    uint8_t month, day, wday, hour, min, sec;
    uint16_t ms;
} net_datetime_t;

typedef enum {
    NET_WIFI_IDLE = 0,
    NET_WIFI_CONNECTING,
    NET_WIFI_CONNECTED,
    NET_WIFI_FAILED,
} net_wifi_state_t;

void net_init(void);
void net_loop(void);

bool net_wifi_is_connected(void);
int  net_wifi_state(void);
const char *net_wifi_ssid(void);
const char *net_wifi_ip(void);
int  net_wifi_rssi(void);
bool net_wifi_has_saved(void);
const char *net_wifi_saved_ssid(void);
const char *net_wifi_saved_pass(void);
void net_wifi_connect(const char *ssid, const char *pass);
void net_wifi_disconnect(void);
void net_wifi_reconnect(void);
void net_wifi_forget(void);

void net_wifi_scan_start(void);
bool net_wifi_scan_running(void);
int  net_wifi_scan_count(void);
const char *net_wifi_scan_ssid(int i);
int  net_wifi_scan_rssi(int i);
bool net_wifi_scan_secure(int i);

bool net_ntp_synced(void);
uint32_t net_uptime_ms(void);
bool net_rtc_get(net_datetime_t *dt);

typedef struct {
    uint8_t valid;
    int code;
    char text[24];
    float temperature;
    float apparent;
    float high;
    float low;
    float humidity;
    float wind;
    float wind_dir;
    float pm2_5;
    int aqi;
    char aqi_level[16];
    int run_index;
    char run_level[16];
    uint32_t server_ts;
    uint32_t fetched_ms;
    char error[32];
} net_weather_t;

void net_weather_set_location(float lat, float lon);
void net_weather_refresh(void);
void net_weather_copy(net_weather_t *out);

#ifdef __cplusplus
}
#endif

#endif
