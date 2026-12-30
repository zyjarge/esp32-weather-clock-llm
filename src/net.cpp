/*
 * ESP32 dashboard network layer: real Wi-Fi management, NTP and LLM quota feed.
 *
 * The UI is plain C and talks to this file through the C API in net.h and
 * llm_data.h.  Wi-Fi scanning/connecting is non-blocking from the UI's point
 * of view: net_loop() advances the state machine on every pass.
 */
#include "net.h"
#include "llm_data.h"
#include "net_config.h"

#include <Arduino.h>
#include <WiFi.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <time.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

/* ---------------------------------------------------------------- helpers */
static void net_copy(char *dst, size_t n, const char *src) {
    if (!dst || n == 0) return;
    if (!src) src = "";
    strncpy(dst, src, n - 1);
    dst[n - 1] = '\0';
}

/* ------------------------------------------------------------- wifi state */
static bool s_inited = false;

static Preferences s_prefs;
static char s_saved_ssid[33];
static char s_saved_pass[65];
static bool s_has_saved = false;

static char s_pending_ssid[33];
static char s_pending_pass[65];
static char s_current_ssid[33];
static char s_ip[16];
static int s_rssi = 0;

static volatile int s_state = NET_WIFI_IDLE;
static volatile bool s_manual_stop = false;
static uint32_t s_last_attempt_ms = 0;
static bool s_ntp_started = false;
static volatile bool s_ntp_ok = false;

#define WIFI_CONNECT_TIMEOUT_MS 30000
#define WIFI_RETRY_MS           15000
#define SCAN_MAX                24

static char s_scan_ssid[SCAN_MAX][33];
static int8_t s_scan_rssi[SCAN_MAX];
static bool s_scan_secure[SCAN_MAX];
static int s_scan_count = 0;
static volatile bool s_scanning = false;
static uint32_t s_scan_start_ms = 0;

/* --------------------------------------------------------------- LLM data */
#define LLM_REFRESH_MS  30000
#define LLM_HTTP_TIMEOUT_MS 5000

static llm_snapshot_t s_llm_snap;
static portMUX_TYPE s_llm_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_llm_refresh = false;
static bool s_llm_task_started = false;
static uint32_t s_llm_last_fetch_ms = 0;

/* ------------------------------------------------------------ weather data */
#define WEATHER_REFRESH_MS 600000UL
#define WEATHER_RETRY_MS    60000UL
#define WEATHER_LAT_NONE    1000.0f

static net_weather_t s_weather_snap;
static portMUX_TYPE s_weather_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_weather_refresh = false;
static volatile float s_weather_lat = WEATHER_LAT_NONE;
static volatile float s_weather_lon = 0.0f;
static bool s_weather_task_started = false;
static uint32_t s_weather_last_fetch_ms = 0;

static void weather_task(void *arg);
static void weather_start(void);

/* --------------------------------------------------------------- scanning */
static void scan_build_results(void) {
    int n = 0;

    for (int i = 0; i < SCAN_MAX; i++) {
        /* scanComplete() returns the number found; WiFi.SSID(i) is valid for
         * 0 <= i < count.  We only ever get here after scanComplete() >= 0,
         * so stop when the driver has no more entries. */
        String ssid = WiFi.SSID(i);
        if (ssid.length() == 0) continue;
        if (ssid.length() > 32) ssid.remove(32);

        int found = -1;
        for (int j = 0; j < n; j++) {
            if (strcmp(s_scan_ssid[j], ssid.c_str()) == 0) {
                found = j;
                break;
            }
        }

        int8_t rssi = (int8_t)WiFi.RSSI(i);
        bool secure = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;

        if (found >= 0) {
            if (rssi > s_scan_rssi[found]) {
                s_scan_rssi[found] = rssi;
                s_scan_secure[found] = secure;
            }
            continue;
        }

        if (n >= SCAN_MAX) break;
        net_copy(s_scan_ssid[n], sizeof(s_scan_ssid[n]), ssid.c_str());
        s_scan_rssi[n] = rssi;
        s_scan_secure[n] = secure;
        n++;
    }

    /* strongest first */
    for (int i = 0; i < n; i++) {
        for (int j = i + 1; j < n; j++) {
            if (s_scan_rssi[j] > s_scan_rssi[i]) {
                int8_t tr = s_scan_rssi[i];
                s_scan_rssi[i] = s_scan_rssi[j];
                s_scan_rssi[j] = tr;

                bool ts = s_scan_secure[i];
                s_scan_secure[i] = s_scan_secure[j];
                s_scan_secure[j] = ts;

                char tmp[33];
                net_copy(tmp, sizeof(tmp), s_scan_ssid[i]);
                net_copy(s_scan_ssid[i], sizeof(s_scan_ssid[i]), s_scan_ssid[j]);
                net_copy(s_scan_ssid[j], sizeof(s_scan_ssid[j]), tmp);
            }
        }
    }

    s_scan_count = n;
}

static void update_scan(uint32_t now) {
    if (!s_scanning) return;

    int16_t r = WiFi.scanComplete();
    if (r >= 0) {
        scan_build_results();
        WiFi.scanDelete();
        s_scanning = false;
        Serial.printf("[wifi] scan done: %d networks\n", s_scan_count);
        /* Scanning while connected can briefly drop the link.  Allow a
         * reconnect attempt on the next pass. */
        if (WiFi.status() != WL_CONNECTED) {
            s_last_attempt_ms = now - WIFI_RETRY_MS;
        }
    } else if (r == WIFI_SCAN_FAILED) {
        s_scan_count = 0;
        s_scanning = false;
        WiFi.scanDelete();
        Serial.println("[wifi] scan failed");
    } else if ((uint32_t)(now - s_scan_start_ms) > 15000UL) {
        s_scan_count = 0;
        s_scanning = false;
        WiFi.scanDelete();
        Serial.println("[wifi] scan timeout");
    }
}

/* ------------------------------------------------------------- saved nets */
static void load_saved(void) {
    s_prefs.begin("espuiwifi", true);
    String ssid = s_prefs.getString("ssid", "");
    String pass = s_prefs.getString("pass", "");
    s_prefs.end();

    net_copy(s_saved_ssid, sizeof(s_saved_ssid), ssid.c_str());
    net_copy(s_saved_pass, sizeof(s_saved_pass), pass.c_str());
    s_has_saved = s_saved_ssid[0] != '\0';
}

static void save_saved(const char *ssid, const char *pass) {
    net_copy(s_saved_ssid, sizeof(s_saved_ssid), ssid);
    net_copy(s_saved_pass, sizeof(s_saved_pass), pass ? pass : "");
    s_has_saved = s_saved_ssid[0] != '\0';

    s_prefs.begin("espuiwifi", false);
    s_prefs.putString("ssid", s_saved_ssid);
    s_prefs.putString("pass", s_saved_pass);
    s_prefs.end();
}

static void erase_saved(void) {
    s_prefs.begin("espuiwifi", false);
    s_prefs.remove("ssid");
    s_prefs.remove("pass");
    s_prefs.end();
    s_saved_ssid[0] = '\0';
    s_saved_pass[0] = '\0';
    s_has_saved = false;
}

/* ------------------------------------------------------------------- NTP */
static void start_ntp(void) {
    configTzTime("CST-8", "ntp.aliyun.com", "ntp1.aliyun.com", "pool.ntp.org");
    s_ntp_ok = false;
    s_ntp_started = true;
    Serial.println("[ntp] configTzTime requested");
}

static void update_ntp(void) {
    if (!s_ntp_started || WiFi.status() != WL_CONNECTED) {
        s_ntp_ok = false;
        return;
    }

    struct tm tm;
    if (getLocalTime(&tm, 0) && tm.tm_year + 1900 >= 2024) {
        if (!s_ntp_ok) Serial.println("[ntp] synced");
        s_ntp_ok = true;
    }
}

/* ------------------------------------------------------------ connect ops */
static void begin_connect(const char *ssid, const char *pass) {
    if (!ssid || !ssid[0]) return;

    if (s_scanning) {
        WiFi.scanDelete();
        s_scanning = false;
        s_scan_count = 0;
    }

    net_copy(s_pending_ssid, sizeof(s_pending_ssid), ssid);
    net_copy(s_pending_pass, sizeof(s_pending_pass), pass ? pass : "");
    s_manual_stop = false;
    s_ntp_ok = false;
    s_ntp_started = false;
    s_state = NET_WIFI_CONNECTING;
    s_last_attempt_ms = millis();

    WiFi.disconnect(false, false);
    if (pass && pass[0]) {
        WiFi.begin(ssid, pass);
    } else {
        WiFi.begin(ssid);
    }
    Serial.printf("[wifi] connecting to %s\n", ssid);
}

/* --------------------------------------------------------------- public */
void net_init(void) {
    if (s_inited) return;
    s_inited = true;

    memset(s_saved_ssid, 0, sizeof(s_saved_ssid));
    memset(s_saved_pass, 0, sizeof(s_saved_pass));
    memset(s_pending_ssid, 0, sizeof(s_pending_ssid));
    memset(s_pending_pass, 0, sizeof(s_pending_pass));
    memset(s_current_ssid, 0, sizeof(s_current_ssid));
    memset(s_ip, 0, sizeof(s_ip));
    memset(s_scan_ssid, 0, sizeof(s_scan_ssid));

    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);
    WiFi.setAutoReconnect(false);
    WiFi.setHostname("esp32-ui");
    load_saved();

    Serial.printf("[wifi] saved network: %s\n", s_has_saved ? s_saved_ssid : "(none)");

    if (s_has_saved) {
        begin_connect(s_saved_ssid, s_saved_pass);
    }

    llm_data_init();
    weather_start();
}

void net_loop(void) {
    if (!s_inited) return;
    uint32_t now = millis();

    update_scan(now);
    update_ntp();

    if (WiFi.status() == WL_CONNECTED) {
        String ssid = WiFi.SSID();
        bool target_ok = s_pending_ssid[0] &&
                         strcmp(ssid.c_str(), s_pending_ssid) == 0;

        if (target_ok || !s_pending_ssid[0]) {
            if (s_state != NET_WIFI_CONNECTED) {
                s_state = NET_WIFI_CONNECTED;
                net_copy(s_current_ssid, sizeof(s_current_ssid), ssid.c_str());
                net_copy(s_ip, sizeof(s_ip), WiFi.localIP().toString().c_str());
                s_rssi = (int)WiFi.RSSI();

                /* Persist the credentials only after a successful join. */
                if (s_pending_ssid[0]) {
                    save_saved(s_pending_ssid, s_pending_pass);
                }
                s_pending_ssid[0] = '\0';
                s_pending_pass[0] = '\0';
                s_manual_stop = false;
                s_ntp_started = false;
                Serial.printf("[wifi] connected: %s ip=%s rssi=%d\n",
                              s_current_ssid, s_ip, s_rssi);
            }
            net_copy(s_current_ssid, sizeof(s_current_ssid), ssid.c_str());
            net_copy(s_ip, sizeof(s_ip), WiFi.localIP().toString().c_str());
            s_rssi = (int)WiFi.RSSI();
            if (!s_ntp_started) start_ntp();
        }
    } else {
        if (s_state == NET_WIFI_CONNECTED) {
            s_state = NET_WIFI_IDLE;
            s_current_ssid[0] = '\0';
            s_ip[0] = '\0';
            s_rssi = 0;
            s_ntp_ok = false;
            s_ntp_started = false;
            s_last_attempt_ms = now - WIFI_RETRY_MS;
            Serial.println("[wifi] disconnected");
        }

        if (s_state == NET_WIFI_CONNECTING &&
            (uint32_t)(now - s_last_attempt_ms) > WIFI_CONNECT_TIMEOUT_MS) {
            s_state = NET_WIFI_FAILED;
            /* Keep the pending credentials: WiFi can still join a few
             * seconds after our UI timeout, and we must persist them then. */
            Serial.println("[wifi] connect timeout");
        }

        if (!s_scanning && !s_manual_stop && s_has_saved &&
            (s_state == NET_WIFI_IDLE || s_state == NET_WIFI_FAILED) &&
            (uint32_t)(now - s_last_attempt_ms) > WIFI_RETRY_MS) {
            begin_connect(s_saved_ssid, s_saved_pass);
        }
    }
}

bool net_wifi_is_connected(void) {
    return WiFi.status() == WL_CONNECTED && s_state == NET_WIFI_CONNECTED;
}

int net_wifi_state(void) {
    return s_state;
}

const char *net_wifi_ssid(void) {
    return s_current_ssid;
}

const char *net_wifi_ip(void) {
    return s_ip;
}

int net_wifi_rssi(void) {
    return s_rssi;
}

bool net_wifi_has_saved(void) {
    return s_has_saved;
}

const char *net_wifi_saved_ssid(void) {
    return s_saved_ssid;
}

const char *net_wifi_saved_pass(void) {
    return s_saved_pass;
}

void net_wifi_connect(const char *ssid, const char *pass) {
    begin_connect(ssid, pass);
}

void net_wifi_disconnect(void) {
    s_manual_stop = true;
    s_pending_ssid[0] = '\0';
    s_pending_pass[0] = '\0';
    WiFi.disconnect(false, false);
    s_state = NET_WIFI_IDLE;
    s_current_ssid[0] = '\0';
    s_ip[0] = '\0';
    s_rssi = 0;
    s_ntp_ok = false;
    s_ntp_started = false;
}

void net_wifi_reconnect(void) {
    if (s_has_saved) {
        begin_connect(s_saved_ssid, s_saved_pass);
    }
}

void net_wifi_forget(void) {
    erase_saved();
    s_manual_stop = true;
    s_pending_ssid[0] = '\0';
    s_pending_pass[0] = '\0';
    WiFi.disconnect(true, false);
    s_state = NET_WIFI_IDLE;
    s_current_ssid[0] = '\0';
    s_ip[0] = '\0';
    s_rssi = 0;
    s_ntp_ok = false;
    s_ntp_started = false;
}

void net_wifi_scan_start(void) {
    if (!s_inited || s_scanning) return;
    s_scanning = true;
    s_scan_count = 0;
    s_scan_start_ms = millis();
    WiFi.scanDelete();
    int16_t r = WiFi.scanNetworks(true, false);
    if (r == WIFI_SCAN_FAILED) {
        s_scanning = false;
        Serial.println("[wifi] scan start failed");
    } else {
        Serial.println("[wifi] scan started");
    }
}

bool net_wifi_scan_running(void) {
    return s_scanning;
}

int net_wifi_scan_count(void) {
    return s_scan_count;
}

const char *net_wifi_scan_ssid(int i) {
    if (i < 0 || i >= s_scan_count) return "";
    return s_scan_ssid[i];
}

int net_wifi_scan_rssi(int i) {
    if (i < 0 || i >= s_scan_count) return -127;
    return s_scan_rssi[i];
}

bool net_wifi_scan_secure(int i) {
    if (i < 0 || i >= s_scan_count) return true;
    return s_scan_secure[i];
}

bool net_ntp_synced(void) {
    return s_ntp_ok;
}

uint32_t net_uptime_ms(void) {
    return millis();
}

bool net_rtc_get(net_datetime_t *dt) {
    if (!dt || !s_ntp_ok) return false;

    struct tm tm;
    if (!getLocalTime(&tm, 0)) return false;
    if (tm.tm_year + 1900 < 2024) return false;

    dt->year = (uint16_t)(tm.tm_year + 1900);
    dt->month = (uint8_t)(tm.tm_mon + 1);
    dt->day = (uint8_t)tm.tm_mday;
    dt->wday = (uint8_t)((tm.tm_wday + 6) % 7);
    dt->hour = (uint8_t)tm.tm_hour;
    dt->min = (uint8_t)tm.tm_min;
    dt->sec = (uint8_t)tm.tm_sec;
    dt->ms = (uint16_t)(millis() % 1000);
    return true;
}

/* -------------------------------------------------------------- LLM feed */
static bool fetch_llm(llm_snapshot_t *out) {
    char err[40] = "http error";
    WiFiClient client;

    if (!client.connect(LLM_RELAY_IP, LLM_RELAY_PORT, 3000)) {
        net_copy(out->error, sizeof(out->error), "relay connect failed");
        return false;
    }
    client.setTimeout(LLM_HTTP_TIMEOUT_MS);

    client.print("GET /api/llm?token=" LLM_TOKEN " HTTP/1.1\r\n"
                 "Host: " LLM_RELAY_HOST "\r\n"
                 "Connection: close\r\n\r\n");

    uint32_t t0 = millis();
    while (!client.available() && client.connected() &&
           (uint32_t)(millis() - t0) < LLM_HTTP_TIMEOUT_MS) {
        vTaskDelay(1);
    }
    if (!client.available()) {
        client.stop();
        net_copy(out->error, sizeof(out->error), "no response");
        return false;
    }

    String status = client.readStringUntil('\n');
    status.trim();
    if (status.indexOf(" 200") < 0) {
        client.stop();
        net_copy(out->error, sizeof(out->error), status.length() ? status.c_str() : "bad status");
        return false;
    }

    int content_length = -1;
    while (true) {
        String line = client.readStringUntil('\n');
        line.trim();
        if (line.length() == 0) break;
        if (line.startsWith("Content-Length:")) {
            content_length = line.substring(15).toInt();
        }
    }

    String body;
    body.reserve(content_length > 0 ? content_length : 4096);

    if (content_length > 0) {
        while ((int)body.length() < content_length) {
            if (client.available()) {
                int c = client.read();
                if (c < 0) break;
                body += (char)c;
            } else if (!client.connected()) {
                break;
            } else {
                vTaskDelay(1);
            }
            if (body.length() > 16384) break;
        }
    } else {
        uint32_t t1 = millis();
        while ((client.connected() || client.available()) &&
               (uint32_t)(millis() - t1) < LLM_HTTP_TIMEOUT_MS) {
            if (client.available()) {
                int c = client.read();
                if (c < 0) break;
                body += (char)c;
            } else {
                vTaskDelay(1);
            }
            if (body.length() > 16384) break;
        }
    }
    client.stop();

    if (body.length() == 0) {
        net_copy(out->error, sizeof(out->error), "empty response");
        return false;
    }

    JsonDocument doc;
    DeserializationError de = deserializeJson(doc, body);
    if (de) {
        snprintf(err, sizeof(err), "json:%s", de.c_str());
        net_copy(out->error, sizeof(out->error), err);
        return false;
    }
    if (!(doc["ok"] | 0)) {
        net_copy(out->error, sizeof(out->error), "api ok=0");
        return false;
    }

    memset(out, 0, sizeof(*out));
    out->valid = 1;
    out->server_ts = doc["ts"] | 0U;
    out->age = doc["age"] | 0.0f;

    JsonArray providers = doc["providers"].as<JsonArray>();
    for (JsonObject p : providers) {
        if (out->nprov >= LLM_MAX_PROVIDERS) break;
        llm_provider_t *q = &out->prov[out->nprov];
        memset(q, 0, sizeof(*q));

        net_copy(q->id, sizeof(q->id), p["id"] | "");
        net_copy(q->name, sizeof(q->name), p["name"] | "");
        q->enabled = (uint8_t)(p["enabled"] | 0);
        q->status = (uint8_t)(p["status"] | 0);
        q->age = p["age"] | 0.0f;
        net_copy(q->tier, sizeof(q->tier), p["tier"] | "");
        q->sub_status = (uint8_t)(p["sub_status"] | 0);
        q->price = p["price"] | 0.0f;
        q->renew = p["renew"] | 0.0f;
        q->auto_renew = (uint8_t)(p["auto"] | 0);

        JsonArray wins = p["windows"].as<JsonArray>();
        for (JsonObject w : wins) {
            if (q->nwin >= LLM_MAX_WINDOWS) break;
            llm_window_t *x = &q->win[q->nwin];
            memset(x, 0, sizeof(*x));
            net_copy(x->id, sizeof(x->id), w["id"] | "");
            x->used = w["used"] | 0.0f;
            x->limit = w["limit"] | 0.0f;
            x->pct = w["pct"] | 0.0f;
            x->reset = w["reset"] | 0.0f;
            q->nwin++;
        }
        out->nprov++;
    }

    out->fetched_ms = millis();
    out->error[0] = '\0';
    return true;
}

static void llm_task(void *arg) {
    (void)arg;
    for (;;) {
        if (!net_wifi_is_connected()) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }

        uint32_t now = millis();
        bool refresh = s_llm_refresh;
        if (!refresh && s_llm_last_fetch_ms != 0 &&
            (uint32_t)(now - s_llm_last_fetch_ms) < LLM_REFRESH_MS) {
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }

        s_llm_refresh = false;
        s_llm_last_fetch_ms = now;

        llm_snapshot_t next;
        memset(&next, 0, sizeof(next));
        bool ok = fetch_llm(&next);

        portENTER_CRITICAL(&s_llm_mux);
        if (ok) {
            s_llm_snap = next;
        } else {
            net_copy(s_llm_snap.error, sizeof(s_llm_snap.error),
                     next.error[0] ? next.error : "fetch failed");
        }
        portEXIT_CRITICAL(&s_llm_mux);

        if (ok) {
            Serial.printf("[llm] fetched %u providers\n", (unsigned)next.nprov);
        } else {
            Serial.printf("[llm] fetch failed: %s\n",
                          next.error[0] ? next.error : "unknown");
        }

        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void llm_data_init(void) {
    if (s_llm_task_started) return;
    s_llm_task_started = true;
    memset(&s_llm_snap, 0, sizeof(s_llm_snap));
    net_copy(s_llm_snap.error, sizeof(s_llm_snap.error), "waiting");
    xTaskCreatePinnedToCore(llm_task, "llm_http", 8192, NULL, 1, NULL, 0);
}

void llm_data_refresh(void) {
    s_llm_refresh = true;
}

void llm_data_copy(llm_snapshot_t *out) {
    if (!out) return;
    portENTER_CRITICAL(&s_llm_mux);
    *out = s_llm_snap;
    portEXIT_CRITICAL(&s_llm_mux);
}

/* --------------------------------------------------------------- weather */
static bool fetch_weather(float lat, float lon, net_weather_t *out) {
    char path[128];
    snprintf(path, sizeof(path),
             "/api/weather?token=" LLM_TOKEN "&lat=%.4f&lon=%.4f", lat, lon);

    WiFiClient client;
    if (!client.connect(LLM_RELAY_IP, LLM_RELAY_PORT, 3000)) {
        net_copy(out->error, sizeof(out->error), "relay connect failed");
        return false;
    }
    client.setTimeout(LLM_HTTP_TIMEOUT_MS);

    client.print("GET ");
    client.print(path);
    client.print(" HTTP/1.1\r\n"
                 "Host: " LLM_RELAY_HOST "\r\n"
                 "Connection: close\r\n\r\n");

    uint32_t t0 = millis();
    while (!client.available() && client.connected() &&
           (uint32_t)(millis() - t0) < LLM_HTTP_TIMEOUT_MS) {
        vTaskDelay(1);
    }
    if (!client.available()) {
        client.stop();
        net_copy(out->error, sizeof(out->error), "no response");
        return false;
    }

    String status = client.readStringUntil('\n');
    status.trim();
    if (status.indexOf(" 200") < 0) {
        client.stop();
        net_copy(out->error, sizeof(out->error),
                 status.length() ? status.c_str() : "bad status");
        return false;
    }

    int content_length = -1;
    while (true) {
        String line = client.readStringUntil('\n');
        line.trim();
        if (line.length() == 0) break;
        if (line.startsWith("Content-Length:")) {
            content_length = line.substring(15).toInt();
        }
    }

    String body;
    body.reserve(content_length > 0 ? content_length : 1024);
    if (content_length > 0) {
        while ((int)body.length() < content_length) {
            if (client.available()) {
                int c = client.read();
                if (c < 0) break;
                body += (char)c;
            } else if (!client.connected()) {
                break;
            } else {
                vTaskDelay(1);
            }
            if (body.length() > 4096) break;
        }
    } else {
        uint32_t t1 = millis();
        while ((client.connected() || client.available()) &&
               (uint32_t)(millis() - t1) < LLM_HTTP_TIMEOUT_MS) {
            if (client.available()) {
                int c = client.read();
                if (c < 0) break;
                body += (char)c;
            } else {
                vTaskDelay(1);
            }
            if (body.length() > 4096) break;
        }
    }
    client.stop();

    if (body.length() == 0) {
        net_copy(out->error, sizeof(out->error), "empty response");
        return false;
    }

    JsonDocument doc;
    DeserializationError de = deserializeJson(doc, body);
    if (de) {
        snprintf(out->error, sizeof(out->error), "json:%s", de.c_str());
        return false;
    }
    if (!(doc["ok"] | 0)) {
        net_copy(out->error, sizeof(out->error), "api ok=0");
        return false;
    }

    memset(out, 0, sizeof(*out));
    out->valid = 1;
    out->server_ts = doc["ts"] | 0U;
    out->code = doc["weather_code"] | 0;
    net_copy(out->text, sizeof(out->text), doc["weather_text"] | "未知");
    out->temperature = doc["temperature"] | 0.0f;
    out->apparent = doc["apparent"] | 0.0f;
    out->high = doc["high"] | 0.0f;
    out->low = doc["low"] | 0.0f;
    out->humidity = doc["humidity"] | 0.0f;
    out->wind = doc["wind"] | 0.0f;
    out->wind_dir = doc["wind_dir"] | 0.0f;
    out->pm2_5 = doc["pm2_5"] | -1.0f;
    out->aqi = doc["aqi"] | -1;
    net_copy(out->aqi_level, sizeof(out->aqi_level), doc["aqi_level"] | "未知");
    out->run_index = doc["run_index"] | -1;
    net_copy(out->run_level, sizeof(out->run_level), doc["run_level"] | "未知");
    out->fetched_ms = millis();
    out->error[0] = '\0';
    return true;
}

static void weather_task(void *arg) {
    (void)arg;
    for (;;) {
        if (!net_wifi_is_connected()) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }

        float lat, lon;
        bool force;
        portENTER_CRITICAL(&s_weather_mux);
        lat = s_weather_lat;
        lon = s_weather_lon;
        force = s_weather_refresh;
        portEXIT_CRITICAL(&s_weather_mux);

        if (lat < -90.0f || lat > 90.0f) {
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }

        uint32_t now = millis();
        if (!force && s_weather_last_fetch_ms != 0 &&
            (uint32_t)(now - s_weather_last_fetch_ms) < WEATHER_REFRESH_MS) {
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }

        portENTER_CRITICAL(&s_weather_mux);
        s_weather_refresh = false;
        portEXIT_CRITICAL(&s_weather_mux);
        s_weather_last_fetch_ms = now;

        net_weather_t next;
        memset(&next, 0, sizeof(next));
        bool ok = fetch_weather(lat, lon, &next);

        float cur_lat, cur_lon;
        portENTER_CRITICAL(&s_weather_mux);
        cur_lat = s_weather_lat;
        cur_lon = s_weather_lon;
        if (fabsf(cur_lat - lat) < 0.0001f && fabsf(cur_lon - lon) < 0.0001f) {
            if (ok) {
                s_weather_snap = next;
            } else {
                net_copy(s_weather_snap.error, sizeof(s_weather_snap.error),
                         next.error[0] ? next.error : "fetch failed");
            }
        }
        portEXIT_CRITICAL(&s_weather_mux);

        if (ok) {
            Serial.printf("[weather] fetched code=%d temp=%.1f high=%.1f low=%.1f aqi=%d %s pm25=%.1f run=%d %s\n",
                          next.code, next.temperature, next.high, next.low,
                          next.aqi, next.aqi_level, next.pm2_5,
                          next.run_index, next.run_level);
        } else {
            Serial.printf("[weather] fetch failed: %s\n",
                          next.error[0] ? next.error : "unknown");
            /* Retry transient failures after one minute instead of waiting
             * for the full ten-minute refresh interval. */
            s_weather_last_fetch_ms = now - WEATHER_REFRESH_MS + WEATHER_RETRY_MS;
        }

        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

static void weather_start(void) {
    if (s_weather_task_started) return;
    s_weather_task_started = true;
    memset(&s_weather_snap, 0, sizeof(s_weather_snap));
    net_copy(s_weather_snap.error, sizeof(s_weather_snap.error), "waiting");
    xTaskCreatePinnedToCore(weather_task, "weather", 6144, NULL, 1, NULL, 0);
}

void net_weather_set_location(float lat, float lon) {
    bool changed = false;
    portENTER_CRITICAL(&s_weather_mux);
    if (s_weather_lat != lat || s_weather_lon != lon) {
        s_weather_lat = lat;
        s_weather_lon = lon;
        s_weather_refresh = true;
        s_weather_snap.valid = 0;
        net_copy(s_weather_snap.error, sizeof(s_weather_snap.error), "waiting");
        changed = true;
    }
    portEXIT_CRITICAL(&s_weather_mux);

    if (changed) {
        Serial.printf("[weather] location %.3f,%.3f\n", lat, lon);
    }
}

void net_weather_refresh(void) {
    portENTER_CRITICAL(&s_weather_mux);
    s_weather_refresh = true;
    portEXIT_CRITICAL(&s_weather_mux);
}

void net_weather_copy(net_weather_t *out) {
    if (!out) return;
    portENTER_CRITICAL(&s_weather_mux);
    *out = s_weather_snap;
    portEXIT_CRITICAL(&s_weather_mux);
}
