// ESP32 UI on ESP32-S3, ST7789 320x240, LVGL 8.4, 4bpp Chinese fonts.
//   TFT: SCLK=12 MOSI=11 MISO=13 CS=10 DC=4 RST=5
//   encoder A=6 B=7, encoder push=15 (OK), K0=16 (BACK)
// Build: esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,UploadSpeed=115200

#include <Arduino.h>
#include <TFT_eSPI.h>
#include <lvgl.h>

#include "src/ui.h"

extern "C" {
#include "src/net.h"
#include "src/llm_data.h"
}

#define PIN_ENC_A    6
#define PIN_ENC_B    7
#define PIN_BTN_OK   15
#define PIN_BTN_BACK 16

static constexpr int W = 320;
static constexpr int H = 240;
static constexpr int DRAW_LINES = 40;

TFT_eSPI tft;
static lv_disp_draw_buf_t s_draw_buf;
static lv_disp_drv_t s_disp_drv;
static lv_color_t s_draw_pixels[W * DRAW_LINES];
/* 4-bit grayscale copy of the frame, for the serial `shot` command. */
static uint8_t s_shot[W * H / 2];

static bool s_sleeping = false;
static uint32_t s_lastInput = 0;

/* ------------------------------------------------------------------ LCD */
static void flushCb(lv_disp_drv_t *drv, const lv_area_t *area,
                    lv_color_t *color_p)
{
    const int x1 = area->x1;
    const int y1 = area->y1;
    const int w = area->x2 - area->x1 + 1;
    const int h = area->y2 - area->y1 + 1;

    /* Keep a 4-bit copy for screenshots even when the panel is asleep. */
    const bool inv = ui_get_invert();
    const uint16_t *src = (const uint16_t *)color_p;
    uint16_t *dst = (uint16_t *)color_p;
    for (int yy = 0; yy < h; yy++) {
        const int sy = y1 + yy;
        for (int xx = 0; xx < w; xx++) {
            const uint16_t c = src[yy * w + xx];
            const uint16_t r = (c >> 11) & 0x1F;
            const uint16_t g = (c >> 5) & 0x3F;
            const uint16_t b = c & 0x1F;
            const uint16_t lum = r * 2 + g * 4 + b * 2;
            uint8_t v = (uint8_t)((lum * 15 + 188) / 376);
            if (inv) v = (uint8_t)(15 - v);
            const int sx = x1 + xx;
            const int idx = sy * (W / 2) + sx / 2;
            if ((sx & 1) == 0) s_shot[idx] = (uint8_t)((s_shot[idx] & 0x0F) | (v << 4));
            else               s_shot[idx] = (uint8_t)((s_shot[idx] & 0xF0) | v);
            if (inv) dst[yy * w + xx] = (uint16_t)(c ^ 0xFFFF);
        }
    }

    if (!s_sleeping) {
        tft.setSwapBytes(true);
        tft.startWrite();
        tft.pushImage(x1, y1, w, h, (const uint16_t *)color_p);
        tft.endWrite();
    }
    lv_disp_flush_ready(drv);
}

static void showHelp(void)
{
    Serial.println("cmds: page | shot | open home/clock/llm/wifi/settings/display/about | next prev ok back lok lback | wifi <ssid> <pass> | scan | llm | weather | wstatus | forget | status | sleep <sec>");
}

static void dumpShot(void)
{
    Serial.println("[shot]");
    for (int y = 0; y < H; y++) {
        const uint8_t *row = s_shot + y * (W / 2);
        for (int x = 0; x < W / 2; x++) Serial.printf("%02x", row[x]);
        Serial.println();
    }
    Serial.println("[end]");
}

/* ---------------------------------------------------------------- input */
static void wakeDisplay(void)
{
    s_sleeping = false;
    s_lastInput = millis();
    lv_obj_invalidate(lv_scr_act());
}

static void handleKey(ui_key_t key, ui_key_kind_t kind)
{
    if (s_sleeping) {
        wakeDisplay();          /* first press only wakes, like the old port */
        return;
    }
    s_lastInput = millis();
    ui_key(key, kind);
}

typedef struct {
    int pin;
    ui_key_t key;
    bool down;
    bool longSent;
    uint32_t t0;
} button_t;

static button_t s_buttons[2] = {
    { PIN_BTN_OK, UI_KEY_OK, false, false, 0 },
    { PIN_BTN_BACK, UI_KEY_BACK, false, false, 0 },
};

static void pollButton(int idx, uint32_t now)
{
    button_t *b = &s_buttons[idx];
    bool d = (digitalRead(b->pin) == LOW);
    if (d && !b->down) {
        b->down = true;
        b->longSent = false;
        b->t0 = now;
    }
    if (d && b->down && !b->longSent && (now - b->t0) >= 600) {
        b->longSent = true;
        handleKey(b->key, UI_LONG);
    }
    if (!d && b->down) {
        if (!b->longSent) handleKey(b->key, UI_PRESS);
        b->down = false;
    }
}

/* Encoder quadrature, same table as the original port. */
static const int8_t QUAD_TABLE[16] = {
     0, -1,  1,  0,
     1,  0,  0, -1,
    -1,  0,  0,  1,
     0,  1, -1,  0
};
static volatile uint8_t s_encState = 0;
static volatile int32_t s_encAccum = 0;
static volatile uint32_t s_encLastEdgeUs = 0;
static portMUX_TYPE s_encMux = portMUX_INITIALIZER_UNLOCKED;

/* Decode every quadrature edge in an ISR. Polling from loop() loses steps
 * whenever LVGL spends several milliseconds flushing the 320x240 display. */
static void IRAM_ATTR encoderIsr(void)
{
    uint32_t t = micros();
    uint8_t st = (uint8_t)((digitalRead(PIN_ENC_A) << 1) | digitalRead(PIN_ENC_B));
    portENTER_CRITICAL_ISR(&s_encMux);
    if (st != s_encState && (uint32_t)(t - s_encLastEdgeUs) >= 400U) {
        s_encLastEdgeUs = t;
        s_encAccum += QUAD_TABLE[(s_encState << 2) | st];
        s_encState = st;
    }
    portEXIT_CRITICAL_ISR(&s_encMux);
}

static void encoderInit(void)
{
    pinMode(PIN_ENC_A, INPUT_PULLUP);
    pinMode(PIN_ENC_B, INPUT_PULLUP);
    s_encState = (uint8_t)((digitalRead(PIN_ENC_A) << 1) | digitalRead(PIN_ENC_B));
    s_encAccum = 0;
    s_encLastEdgeUs = micros();
    attachInterrupt(digitalPinToInterrupt(PIN_ENC_A), encoderIsr, CHANGE);
    attachInterrupt(digitalPinToInterrupt(PIN_ENC_B), encoderIsr, CHANGE);
}

static int16_t pollEncoder(void)
{
    int16_t det = 0;
    portENTER_CRITICAL(&s_encMux);
    if (s_encAccum >= 4 || s_encAccum <= -4) {
        det = (int16_t)(s_encAccum / 4);
        s_encAccum -= det * 4;
    }
    portEXIT_CRITICAL(&s_encMux);
    return det;
}

/* ------------------------------------------------------------- serial */
static char s_cmd[160];
static size_t s_cmdLen = 0;

static void serialCommand(char *line)
{
    if (!line[0]) return;
    if (!strncmp(line, "wifi ", 5)) {
        char *ssid = line + 5;
        char *pass = strchr(ssid, ' ');
        if (pass) *pass++ = '\0'; else pass = (char *)"";
        Serial.printf("[cmd] wifi <%s>\n", ssid);
        net_wifi_connect(ssid, pass);
    } else if (!strcmp(line, "scan")) {
        net_wifi_scan_start();
    } else if (!strcmp(line, "llm")) {
        llm_data_refresh();
    } else if (!strcmp(line, "weather")) {
        net_weather_refresh();
        Serial.println("[cmd] weather refresh");
    } else if (!strcmp(line, "wstatus")) {
        net_weather_t w;
        net_weather_copy(&w);
        Serial.printf("[cmd] weather valid=%d code=%d temp=%.1f high=%.1f low=%.1f hum=%.0f aqi=%d %s pm25=%.1f run=%d %s err=%s\n",
                      (int)w.valid, w.code, w.temperature, w.high, w.low,
                      w.humidity, w.aqi, w.aqi_level, w.pm2_5,
                      w.run_index, w.run_level, w.error);
    } else if (!strcmp(line, "forget")) {
        net_wifi_forget();
        Serial.println("[cmd] forgot saved network");
    } else if (!strcmp(line, "status")) {
        Serial.printf("[cmd] connected=%d state=%d ssid=%s ip=%s rssi=%d ntp=%d\n",
                      (int)net_wifi_is_connected(), net_wifi_state(), net_wifi_ssid(),
                      net_wifi_ip(), net_wifi_rssi(), (int)net_ntp_synced());
    } else if (!strcmp(line, "page")) {
        Serial.printf("[cmd] page=%s\n", ui_page_name());
    } else if (!strcmp(line, "shot")) {
        dumpShot();
    } else if (!strcmp(line, "invert")) {
        Serial.println("[cmd] use Settings > Display > 反色");
    } else if (!strncmp(line, "sleep ", 6)) {
        Serial.println("[cmd] sleep uses the saved auto-sleep setting");
    } else if (!strncmp(line, "open ", 5)) {
        ui_open_named(line + 5);
    } else if (!strcmp(line, "next")) {
        handleKey(UI_KEY_NEXT, UI_PRESS);
    } else if (!strcmp(line, "prev")) {
        handleKey(UI_KEY_PREV, UI_PRESS);
    } else if (!strcmp(line, "ok")) {
        handleKey(UI_KEY_OK, UI_PRESS);
    } else if (!strcmp(line, "back")) {
        handleKey(UI_KEY_BACK, UI_PRESS);
    } else if (!strcmp(line, "lok")) {
        handleKey(UI_KEY_OK, UI_LONG);
    } else if (!strcmp(line, "lback")) {
        handleKey(UI_KEY_BACK, UI_LONG);
    } else {
        showHelp();
    }
}

static void serialPoll(void)
{
    while (Serial.available()) {
        int c = Serial.read();
        if (c == '\r' || c == '\n') {
            s_cmd[s_cmdLen] = '\0';
            if (s_cmdLen) serialCommand(s_cmd);
            s_cmdLen = 0;
        } else if (s_cmdLen + 1 < sizeof(s_cmd)) {
            s_cmd[s_cmdLen++] = (char)c;
        }
    }
}

/* -------------------------------------------------------------- setup */
void setup()
{
    Serial.begin(115200);
    while (!Serial && millis() < 1500) delay(10);

    tft.init();
    tft.setRotation(1);
    tft.setSwapBytes(true);
    tft.fillScreen(TFT_BLACK);

    memset(s_shot, 0, sizeof(s_shot));
    lv_init();
    lv_disp_draw_buf_init(&s_draw_buf, s_draw_pixels, NULL, W * DRAW_LINES);
    lv_disp_drv_init(&s_disp_drv);
    s_disp_drv.hor_res = W;
    s_disp_drv.ver_res = H;
    s_disp_drv.flush_cb = flushCb;
    s_disp_drv.draw_buf = &s_draw_buf;
    lv_disp_drv_register(&s_disp_drv);

    pinMode(PIN_BTN_OK, INPUT_PULLUP);
    pinMode(PIN_BTN_BACK, INPUT_PULLUP);
    encoderInit();

    ui_init();
    net_init();
    ui_open_page(UI_PAGE_CLOCK);   /* Home is one long K0 away */
    s_lastInput = millis();
    lv_timer_handler();

    Serial.println("ESP32 UI started");
    showHelp();
}

/* --------------------------------------------------------------- loop */
void loop()
{
    static uint32_t lastTick = 0;
    const uint32_t now = millis();
    lv_tick_inc(now - lastTick);
    lastTick = now;

    pollButton(0, now);
    pollButton(1, now);

    int16_t det = pollEncoder();
    while (det > 0) { handleKey(UI_KEY_NEXT, UI_PRESS); det--; }
    while (det < 0) { handleKey(UI_KEY_PREV, UI_PRESS); det++; }

    serialPoll();
    net_loop();

    /* run UI logic at roughly 60 Hz, then let LVGL render */
    static uint32_t nextUi = 0;
    if ((int32_t)(now - nextUi) >= 0) {
        nextUi = now + 16;
        ui_tick();
    }
    lv_timer_handler();

    int sleepSec = ui_get_autosleep();
    if (sleepSec > 0 && !s_sleeping && (millis() - s_lastInput) > (uint32_t)sleepSec * 1000U) {
        s_sleeping = true;
        tft.fillScreen(TFT_BLACK);
    }

    delay(2);
}
