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


def collect_weather(lat: float, lon: float) -> dict:
    """Fetch current conditions and today's range from Open-Meteo.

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
