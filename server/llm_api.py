#!/usr/bin/env python3
"""Small read-only API for the ESP32 dashboard.

Serves LLM Monitor Prometheus metrics and an Open-Meteo weather lookup
through one compact JSON API. Bound to localhost and intended to be
exposed through a reverse proxy or FRP.

Configuration is via environment variables:
  PROM_URL   Prometheus base URL (default http://127.0.0.1:9090)
  API_TOKEN  required shared token checked on /api/* requests
  PORT       listen port on 127.0.0.1 (default 18080)
"""
from __future__ import annotations

import json
import os
import time
import urllib.parse
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PROM = os.environ.get("PROM_URL", "http://127.0.0.1:9090")
TOKEN = os.environ.get("API_TOKEN", "")
PORT = int(os.environ.get("PORT", "18080"))

PROVIDER_ORDER = ["minimaxi", "kimi_code", "glm_max", "glm_pro", "opencode_go", "chatgpt"]
PROVIDER_NAMES = {
    "minimaxi": "Minimax",
    "kimi_code": "Kimi Code",
    "glm_max": "GLM Max",
    "glm_pro": "GLM Pro",
    "opencode_go": "OpenCode Go",
    "chatgpt": "ChatGPT",
}
WINDOW_ORDER = ["5h", "weekly", "monthly", "booster", "mcp_monthly"]

WEATHER_TTL = 300
WEATHER_CACHE: dict[tuple[float, float], dict] = {}
AIR_TTL = 1800
AIR_CACHE: dict[tuple[float, float], dict] = {}
WEATHER_CODES = {
    0: "晴",
    1: "晴间多云",
    2: "多云",
    3: "阴",
    45: "雾",
    48: "雾",
    51: "小雨",
    53: "小雨",
    55: "小雨",
    56: "冻雨",
    57: "冻雨",
    61: "小雨",
    63: "中雨",
    65: "大雨",
    66: "冻雨",
    67: "冻雨",
    71: "小雪",
    73: "中雪",
    75: "大雪",
    77: "阵雪",
    80: "阵雨",
    81: "阵雨",
    82: "大雨",
    85: "阵雪",
    86: "阵雪",
    95: "雷阵雨",
    96: "冰雹",
    99: "冰雹",
}


def weather_text(code: int) -> str:
    return WEATHER_CODES.get(code, "未知")


def rounded(value, digits: int = 1) -> float:
    try:
        return round(float(value), digits)
    except (TypeError, ValueError):
        return 0.0


def clamp(value: float, low: float = 0.0, high: float = 100.0) -> float:
    return max(low, min(high, value))


def temp_score(temp: float) -> float:
    """Thermal comfort score: ideal range is 10-20 C."""
    if 10.0 <= temp <= 20.0:
        return 100.0
    if temp < 10.0:
        if temp >= 0.0:
            return 100.0 - 3.0 * (10.0 - temp)
        return max(0.0, 70.0 - 4.0 * (-temp))
    if temp <= 28.0:
        return 100.0 - 3.0 * (temp - 20.0)
    if temp <= 35.0:
        return 76.0 - 5.0 * (temp - 28.0)
    if temp < 40.0:
        return 41.0 - 8.0 * (temp - 35.0)
    return 0.0


def wind_score(wind: float) -> float:
    """Mechanical wind penalty; wind is in km/h."""
    if wind <= 10.0:
        return 100.0
    if wind <= 20.0:
        return 100.0 - 2.0 * (wind - 10.0)
    if wind <= 30.0:
        return 80.0 - 3.0 * (wind - 20.0)
    if wind <= 40.0:
        return 50.0 - 4.0 * (wind - 30.0)
    return 0.0


def haze_score(pm25: float) -> float:
    """PM2.5 penalty on a 0-100 scale."""
    if pm25 <= 15.0:
        return 100.0
    if pm25 <= 35.0:
        return 100.0 - (pm25 - 15.0)
    if pm25 <= 75.0:
        return 80.0 - 0.75 * (pm25 - 35.0)
    if pm25 <= 115.0:
        return 50.0 - 0.625 * (pm25 - 75.0)
    if pm25 <= 150.0:
        return 25.0 - 0.6 * (pm25 - 115.0)
    return 0.0


def running_index(temp: float, wind: float, pm25: float) -> tuple[int, str]:
    """Outdoor running index (RQI), 0-100 with safety caps.

    Temperature is dry-bulb air temperature so that wind is not counted
    twice. Haze uses measured PM2.5 instead of a boolean smoke flag.
    """
    if pm25 < 0.0:
        return -1, "未知"
    score = (0.50 * temp_score(temp) +
             0.20 * wind_score(wind) +
             0.30 * haze_score(pm25))
    if pm25 >= 250.0:
        score = 0.0
    elif pm25 >= 150.0:
        score = min(score, 25.0)
    elif pm25 >= 115.0:
        score = min(score, 40.0)
    elif pm25 >= 75.0:
        score = min(score, 70.0)
    if temp >= 35.0 or temp <= -10.0:
        score = min(score, 35.0)
    if wind >= 40.0:
        score = min(score, 30.0)
    score = int(round(clamp(score)))
    if score >= 85:
        level = "极佳"
    elif score >= 70:
        level = "适宜"
    elif score >= 55:
        level = "一般"
    elif score >= 40:
        level = "较差"
    else:
        level = "不宜"
    return score, level


PM25_BP = [
    (0.0, 0), (35.0, 50), (75.0, 100), (115.0, 150),
    (150.0, 200), (250.0, 300), (350.0, 400), (500.0, 500),
]
PM10_BP = [
    (0.0, 0), (50.0, 50), (150.0, 100), (250.0, 150),
    (350.0, 200), (420.0, 300), (500.0, 400), (600.0, 500),
]


def iaqi_piecewise(value: float, bps: list) -> int:
    """China HJ 633 IAQI from 24h concentration breakpoints."""
    for (c_lo, i_lo), (c_hi, i_hi) in zip(bps, bps[1:]):
        if value <= c_hi:
            if value < c_lo:
                return i_lo
            return int(round((i_hi - i_lo) * (value - c_lo) / (c_hi - c_lo) + i_lo))
    return 500


def aqi_info(pm25: float, pm10: float) -> tuple[int, str]:
    """China national AQI (HJ 633) and level; (-1, '未知') when PM2.5 is unavailable."""
    if pm25 < 0.0:
        return -1, "未知"
    idx = iaqi_piecewise(pm25, PM25_BP)
    if pm10 >= 0.0:
        idx = max(idx, iaqi_piecewise(pm10, PM10_BP))
    if idx <= 50:
        level = "优"
    elif idx <= 100:
        level = "良"
    elif idx <= 150:
        level = "轻度污染"
    elif idx <= 200:
        level = "中度污染"
    elif idx <= 300:
        level = "重度污染"
    else:
        level = "严重污染"
    return idx, level


def collect_air_quality(lat: float, lon: float) -> dict:
    """Fetch current PM2.5/AQI, cached for 30 minutes.

    Air quality failure must not break the weather request: it returns
    pm2_5=-1 so the running index becomes unknown while the forecast still
    renders normally.
    """
    key = (round(lat, 2), round(lon, 2))
    now = time.time()
    cached = AIR_CACHE.get(key)
    if cached and now - cached["ts"] < AIR_TTL:
        return dict(cached["data"])

    params = urllib.parse.urlencode({
        "latitude": f"{lat:.4f}",
        "longitude": f"{lon:.4f}",
        "current": "pm2_5,pm10,us_aqi",
        "timezone": "auto",
    })
    url = "https://air-quality-api.open-meteo.com/v1/air-quality?" + params
    req = urllib.request.Request(url, headers={"User-Agent": "esp32-ui-weather/1.0"})
    try:
        with urllib.request.urlopen(req, timeout=3) as r:
            doc = json.load(r)
        current = doc.get("current") or {}
        pm = current.get("pm2_5")
        if pm is None:
            raise ValueError("pm2_5 missing")
        data = {
            "pm2_5": rounded(pm),
            "pm10": rounded(current.get("pm10")),
            "us_aqi": int(round(float(current.get("us_aqi") or 0))),
        }
        AIR_CACHE[key] = {"ts": now, "data": data}
        return data
    except Exception:
        return {"pm2_5": -1.0, "pm10": -1.0, "us_aqi": -1}


def collect_weather(lat: float, lon: float) -> dict:
    """Fetch current conditions, today's range and air quality from Open-Meteo.

    Results are cached per rounded coordinate pair for a few minutes, so
    several dashboard refreshes and a city switch back do not hit the
    upstream service repeatedly.
    """
    key = (round(lat, 2), round(lon, 2))
    now = time.time()
    cached = WEATHER_CACHE.get(key)
    if cached and now - cached["ts"] < WEATHER_TTL:
        out = dict(cached["data"])
        out["ts"] = int(now)
        out["age"] = round(now - cached["ts"], 1)
        return out

    params = urllib.parse.urlencode({
        "latitude": f"{lat:.4f}",
        "longitude": f"{lon:.4f}",
        "current": "temperature_2m,relative_humidity_2m,apparent_temperature,"
                   "weather_code,wind_speed_10m,wind_direction_10m",
        "daily": "temperature_2m_max,temperature_2m_min",
        "timezone": "auto",
        "forecast_days": 1,
    })
    url = "https://api.open-meteo.com/v1/forecast?" + params
    req = urllib.request.Request(url, headers={"User-Agent": "esp32-ui-weather/1.0"})
    with urllib.request.urlopen(req, timeout=10) as r:
        doc = json.load(r)

    current = doc.get("current") or {}
    daily = doc.get("daily") or {}
    highs = daily.get("temperature_2m_max") or []
    lows = daily.get("temperature_2m_min") or []
    code = int(current.get("weather_code") or 0)
    air = collect_air_quality(lat, lon)
    aqi, aqi_level = aqi_info(air["pm2_5"], air["pm10"])
    run_index, run_level = running_index(
        rounded(current.get("temperature_2m")),
        rounded(current.get("wind_speed_10m")),
        air["pm2_5"],
    )
    body = {
        "ok": 1,
        "ts": int(now),
        "age": 0.0,
        "lat": round(lat, 4),
        "lon": round(lon, 4),
        "weather_code": code,
        "weather_text": weather_text(code),
        "temperature": rounded(current.get("temperature_2m")),
        "apparent": rounded(current.get("apparent_temperature")),
        "humidity": rounded(current.get("relative_humidity_2m")),
        "wind": rounded(current.get("wind_speed_10m")),
        "wind_dir": rounded(current.get("wind_direction_10m")),
        "high": rounded(highs[0] if highs else None),
        "low": rounded(lows[0] if lows else None),
        "pm2_5": air["pm2_5"],
        "pm10": air["pm10"],
        "us_aqi": air["us_aqi"],
        "aqi": aqi,
        "aqi_level": aqi_level,
        "run_index": run_index,
        "run_level": run_level,
    }
    WEATHER_CACHE[key] = {"ts": now, "data": body}
    out = dict(body)
    out["ts"] = int(now)
    return out


def query(metric: str) -> list[dict]:
    url = PROM + "/api/v1/query?" + urllib.parse.urlencode({"query": metric})
    with urllib.request.urlopen(url, timeout=4) as r:
        doc = json.load(r)
    if doc.get("status") != "success":
        raise RuntimeError("prometheus query failed")
    return doc["data"]["result"]


def number(value: str) -> float:
    try:
        return float(value)
    except (TypeError, ValueError):
        return 0.0


def collect() -> dict:
    series = {}
    for metric in (
        "llm_quota_percent",
        "llm_quota_used",
        "llm_quota_limit",
        "llm_quota_reset_seconds",
        "llm_scraper_status",
        "llm_provider_enabled",
        "llm_scrape_age_seconds",
        "llm_subscription_status",
        "llm_subscription_price",
        "llm_subscription_renew_seconds",
        "llm_subscription_auto_renew",
    ):
        for row in query(metric):
            label = row.get("metric", {})
            series.setdefault(metric, []).append((label, number(row["value"][1])))

    providers: dict[str, dict] = {}

    def provider(pid: str) -> dict:
        return providers.setdefault(pid, {
            "id": pid,
            "name": PROVIDER_NAMES.get(pid, pid),
            "enabled": 1,
            "status": 0,
            "age": 0.0,
            "tier": "",
            "sub_status": 0,
            "price": 0.0,
            "renew": -1,
            "auto": 0,
            "windows": {},
        })

    for label, value in series.get("llm_quota_percent", []):
        pid = label.get("provider", "?")
        win = label.get("window", "?")
        provider(pid)["windows"].setdefault(win, {"id": win, "used": 0.0, "limit": 0.0,
                                                  "pct": 0.0, "reset": -1})["pct"] = value
    for label, value in series.get("llm_quota_used", []):
        pid = label.get("provider", "?")
        win = label.get("window", "?")
        provider(pid)["windows"].setdefault(win, {"id": win, "used": 0.0, "limit": 0.0,
                                                  "pct": 0.0, "reset": -1})["used"] = value
    for label, value in series.get("llm_quota_limit", []):
        pid = label.get("provider", "?")
        win = label.get("window", "?")
        provider(pid)["windows"].setdefault(win, {"id": win, "used": 0.0, "limit": 0.0,
                                                  "pct": 0.0, "reset": -1})["limit"] = value
    for label, value in series.get("llm_quota_reset_seconds", []):
        pid = label.get("provider", "?")
        win = label.get("window", "?")
        provider(pid)["windows"].setdefault(win, {"id": win, "used": 0.0, "limit": 0.0,
                                                  "pct": 0.0, "reset": -1})["reset"] = value

    for label, value in series.get("llm_scraper_status", []):
        provider(label.get("provider", "?"))["status"] = int(value)
    for label, value in series.get("llm_provider_enabled", []):
        provider(label.get("provider", "?"))["enabled"] = int(value)
    for label, value in series.get("llm_scrape_age_seconds", []):
        provider(label.get("provider", "?"))["age"] = value

    for label, value in series.get("llm_subscription_status", []):
        p = provider(label.get("provider", "?"))
        p["tier"] = label.get("tier", "")
        p["sub_status"] = int(value)
    for label, value in series.get("llm_subscription_price", []):
        provider(label.get("provider", "?"))["price"] = value
    for label, value in series.get("llm_subscription_renew_seconds", []):
        provider(label.get("provider", "?"))["renew"] = value
    for label, value in series.get("llm_subscription_auto_renew", []):
        provider(label.get("provider", "?"))["auto"] = int(value)

    order = {pid: i for i, pid in enumerate(PROVIDER_ORDER)}
    out = []
    max_age = 0.0
    for pid in sorted(providers, key=lambda x: (order.get(x, 999), x)):
        p = providers[pid]
        windows = sorted(
            p["windows"].values(),
            key=lambda w: (WINDOW_ORDER.index(w["id"]) if w["id"] in WINDOW_ORDER else 99, w["id"]),
        )
        p["windows"] = windows
        max_age = max(max_age, p["age"])
        out.append(p)

    return {
        "ok": 1,
        "ts": int(time.time()),
        "age": round(max_age, 3),
        "providers": out,
    }


class Handler(BaseHTTPRequestHandler):
    def send_json(self, code: int, body: dict) -> None:
        data = json.dumps(body, separators=(",", ":")).encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self) -> None:  # noqa: N802
        path = urllib.parse.urlparse(self.path)
        if path.path == "/health":
            self.send_json(200, {"ok": 1, "service": "llm-esp-api"})
            return
        qs = urllib.parse.parse_qs(path.query)
        if path.path not in ("/api/llm", "/api/weather"):
            self.send_json(404, {"ok": 0, "error": "not found"})
            return
        if qs.get("token", [""])[0] != TOKEN:
            self.send_json(403, {"ok": 0, "error": "forbidden"})
            return
        try:
            if path.path == "/api/weather":
                lat = float(qs.get("lat", [""])[0])
                lon = float(qs.get("lon", [""])[0])
                if not (-90.0 <= lat <= 90.0 and -180.0 <= lon <= 180.0):
                    raise ValueError("lat/lon out of range")
                self.send_json(200, collect_weather(lat, lon))
            else:
                self.send_json(200, collect())
        except ValueError:
            self.send_json(400, {"ok": 0, "error": "bad lat/lon"})
        except Exception as exc:  # keep the ESP32 happy with a small error body
            self.send_json(502, {"ok": 0, "error": str(exc)[:120]})

    def log_message(self, fmt: str, *args) -> None:
        print("%s %s" % (self.address_string(), fmt % args), flush=True)


if __name__ == "__main__":
    if not TOKEN:
        raise SystemExit("API_TOKEN must be set")
    ThreadingHTTPServer(("127.0.0.1", PORT), Handler).serve_forever()
