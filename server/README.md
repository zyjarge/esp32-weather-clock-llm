# Relay server

`llm_api.py` is a small read-only Python 3 service that exposes LLM quota data
from Prometheus and weather data from Open-Meteo to the ESP32. It uses only the
Python standard library.

## Configuration

The service is configured with environment variables:

| Variable | Default | Description |
| --- | --- | --- |
| `API_TOKEN` | *(required)* | Shared token required by `/api/llm` and `/api/weather` |
| `PROM_URL` | `http://127.0.0.1:9090` | Prometheus base URL |
| `PORT` | `18080` | Listen port on `127.0.0.1` |

## Run locally

```bash
API_TOKEN='replace-with-a-long-random-token' \
PROM_URL='http://127.0.0.1:9090' \
PORT=18080 \
python3 llm_api.py
```

Endpoints:

- `GET /health` — unauthenticated readiness check.
- `GET /api/llm?token=...` — provider quota snapshot from Prometheus `llm_*` metrics, including ChatGPT (`provider="chatgpt"`).
- `GET /api/weather?token=...&lat=...&lon=...` — current weather, daily high/low, air quality and running index from Open-Meteo. The response includes `pm2_5`, `pm10`, `us_aqi`, `aqi`/`aqi_level` (China HJ 633 AQI computed from PM2.5 and PM10 IAQI) and `run_index`/`run_level`. Weather is cached for 5 minutes and air quality for 30 minutes; if the air-quality request fails, `pm2_5=-1` and `aqi=-1` while the weather response remains available.

Both API endpoints return small JSON objects; HTTP errors also return JSON with
an `ok` field.

## systemd example

Place the script at `/opt/llm-esp-api/llm_api.py` and the secrets in a
root-readable environment file:

```ini
[Unit]
Description=ESP32 dashboard relay API
After=network-online.target prometheus.service
Wants=network-online.target

[Service]
Type=simple
WorkingDirectory=/opt/llm-esp-api
EnvironmentFile=/etc/llm-esp-api.env
ExecStart=/usr/bin/python3 /opt/llm-esp-api/llm_api.py
Restart=always
RestartSec=3

[Install]
WantedBy=multi-user.target
```

`/etc/llm-esp-api.env`:

```bash
API_TOKEN=replace-with-a-long-random-token
PROM_URL=http://127.0.0.1:9090
PORT=18080
```

```bash
sudo chmod 600 /etc/llm-esp-api.env
sudo systemctl daemon-reload
sudo systemctl enable --now llm-esp-api.service
```

## Exposing the service

The API listens on localhost only. A reverse proxy or an FRP HTTP tunnel can
forward it to the ESP32. See `frpc.example.toml` for a client configuration.
The matching server-side HTTP vhost should use the same custom domain that the
ESP32 sends in its `Host` header.

The relay in `src/net.cpp` is configured with `LLM_RELAY_IP`, `LLM_RELAY_PORT`,
`LLM_RELAY_HOST` and `LLM_TOKEN` in the local, git-ignored `src/net_config.h`.

> The built-in HTTP endpoints use a token in the query string. For an untrusted
> network, terminate TLS at a reverse proxy and avoid putting the shared token
> in a URL that is logged publicly.
