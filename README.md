# ESP32 UI — 天气时钟 / LLM 用量 / WiFi 管理

一个运行在 **ESP32-S3 + 2.4 寸 ST7789 320×240 彩屏**上的桌面仪表盘，使用 **LVGL 8.4** 和 4bpp 抗锯齿中文字体。包含数字翻牌时钟、城市天气、大模型配额圆环、真实 WiFi 管理以及设置/关于页面。

## 页面预览

![Home](preview/home.png)
![Display](preview/display.png)
![About](preview/about.png)

> 公开仓库只保留了不含真实 WiFi 名称、位置和账户用量的通用页面截图。完整界面（时钟/天气、LLM 圆环、WiFi、设置）以源码为准。

## 功能

- **Home**：4 张大卡片（时钟、LLM 用量、设置、关于），编码器选择、OK 进入。
- **时钟 / 天气**：全屏深色渐变主题；顶部横幅左侧显示城市、右侧显示日期；6 张翻牌卡片带轻量上下牌折叠动画、牌面变暗、铰链阴影、末尾回弹、多数字 60ms 从右到左错峰。下方天气面板左右分栏：左栏为大号天气图标与温度（个位数用 88px 大字、负数/两位数自动用 48px）、天气现象和最高/最低温；右栏上方为湿度、风向/风力、PM2.5 三行环境数据，下方为两个按等级变色的圆角徽章——国标 AQI（`AQI 41 优`）和户外跑步指数（`跑步指数 86 极佳`）。徽章使用对应等级色的半透明底色、描边和文字。整体按 WMO 天气码切换主题色，编码器旋转可直接切换城市。
- **LLM 用量**：MINI / KIMI / GLM / GPT 四个 provider；Apple Watch 风格三层同心圆环分别显示 5 小时、7 天、30 天（不足时回退到 MCP / 加油包）；右侧显示百分比和重置倒计时；多余的配额在底部显示一行。ChatGPT 只有 5 小时和 7 天窗口，因此显示两层圆环。
- **无线网络**：扫描、选择 SSID、逐字符输入密码、连接、查看 IP/RSSI/NTP 状态、长按 OK 忘记网络。
- **设置**：亮度、无线网络、城市、显示（反色 / 自动休眠 / 动效）、重置。
- **关于**：版本、硬件、字体和功能说明。

## 硬件

| 功能 | GPIO |
| --- | --- |
| TFT SCLK / MOSI / MISO | 12 / 11 / 13（本模块未使用 MISO） |
| TFT CS / DC / RST | 10 / 4 / 5 |
| 编码器 A / B | 6 / 7 |
| 编码器按下（OK） | 15 |
| K0（BACK） | 16 |

屏幕为 2.4 寸 ST7789 320×240 12-pin 模块，`TFT_INVERSION_OFF`；主控为 ESP32-S3 N16R8（16MB Flash + 8MB OPI PSRAM）。其他硬件请修改 `config/TFT_eSPI_User_Setup.h` 中的引脚和驱动设置。

## 软件依赖

- Arduino ESP32 core 3.3.x
- TFT_eSPI 2.5.43
- LVGL 8.4.0
- ArduinoJson 7.4.3

### 编译前配置

1. 安装上述 Arduino 库。
2. 把 `config/TFT_eSPI_User_Setup.h` 复制为 TFT_eSPI 库目录下的 `User_Setup.h`。
3. 把 `config/lv_conf.h` 放到 LVGL 库目录的同级目录中（与 LVGL 的常规配置方式一致）。
4. 复制固件连接配置：

   ```bash
   cp src/net_config.h.example src/net_config.h
   ```

   然后在 `src/net_config.h` 中填入自己的中继地址、Host 和 API token。该文件已加入 `.gitignore`，不会被提交。

5. 编译并上传（按实际串口修改端口）：

   ```bash
   arduino-cli compile --fqbn 'esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,UploadSpeed=115200' ESP32_UI_LVGL
   arduino-cli upload -p /dev/cu.usbserial-XXXX --fqbn 'esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,UploadSpeed=115200' ESP32_UI_LVGL
   ```

参考构建尺寸：**1,283,183 bytes（约 97% flash）**，全局变量 **184,260 bytes（约 56% RAM）**。固件较大，请确认分区方案能容纳 app。

## 网络与数据链路

固件不直接连接 Prometheus 或天气服务。`server/llm_api.py` 是一个只读的小型 API，读取 Prometheus 的 `llm_*` 指标并请求 Open-Meteo，再通过 HTTP 中继暴露给 ESP32：

```
ESP32
  → HTTP relay /api/llm?token=...
  → HTTP relay /api/weather?token=...&lat=...&lon=...
      → reverse proxy / FRP
      → server/llm_api.py
          ├── Prometheus (/api/llm)
          └── Open-Meteo (/api/weather)
```

- `/api/llm` 返回 provider 配额、订阅、状态和重置时间；当前包括 MiniMax、Kimi、GLM 和 ChatGPT（`provider="chatgpt"`，5 小时 / 7 天两个窗口）。
- `/api/weather` 接受经纬度，返回天气、温度、体感、湿度、风、风向、当日最高/最低，以及 PM2.5、PM10、US AQI、中国国家标准 AQI（`aqi` / `aqi_level`）和跑步指数（`run_index` / `run_level`）；天气缓存 5 分钟，空气质量缓存 30 分钟。空气质量请求失败时天气仍可用，PM2.5 与 AQI 返回 `-1`，对应指数显示为未知。
- 国标 AQI 按 HJ 633 对 PM2.5 和 PM10 分别计算 IAQI 后取最大值：0–50 优、51–100 良、101–150 轻度污染、151–200 中度污染、201–300 重度污染、>300 严重污染（对应颜色：绿、黄、橙、红、紫、品红）。注意 Open-Meteo 的 `us_aqi` 采用美国标准（同样 PM2.5 数值会明显偏高），界面显示的是国标 `aqi`。
- 天气在 ESP32 上按 10 分钟刷新，失败后 1 分钟重试；切换城市后立即清空旧数据并刷新。
- 跑步指数：温度 50% + 风力 20% + 雾霾 30%（干球温度避免与风力重复扣分），并叠加高温、严寒、强风和污染上限；分数 85–100 极佳、70–84 适宜、55–69 一般、40–54 较差、低于 40 不宜。
- LLM 数据在 ESP32 上按 30 秒刷新。
- ESP32 的 `src/net.cpp` 使用原始 `WiFiClient` 手写 HTTP 请求，以便设置与连接地址不同的 `Host` 头。API token 来自本地未提交的 `src/net_config.h`。

服务端部署、环境变量和 systemd 示例见 [`server/README.md`](server/README.md)。

### 本地数据

- WiFi 凭据保存在 NVS 命名空间 `espuiwifi`；只有连接成功后才写入。
- 界面偏好保存在 NVS 命名空间 `espui`（亮度、反色、自动休眠、动效、城市）。
- 设备 hostname 为 `esp32-ui`。
- 默认自动休眠为“从不”；可在“设置 → 显示”中改为 30/60 秒。
- 不保存任何 API token 到设备偏好中，token 只存在于本地编译配置。

## 交互

- 编码器旋转：PREV / NEXT；A/B 双边沿中断 + 400µs 去抖。
- 编码器按下：OK。
- K0 短按：在时钟与 LLM 页面之间快速切换（长按后返回 Home）。
- 长按 K0：全局返回 Home。
- 长按 OK：WiFi 页面中重新扫描 / 确认连接 / 忘记网络。
- Home 默认选中时钟；开机默认进入时钟页。

## 字体与图形

中文字体来自 **Noto Sans CJK SC Medium**，通过 LVGL 官方 `lv_font_conv` 1.5.2 生成 4bpp 子集：

```bash
npx lv_font_conv@1.5.2 --font NotoSansCJKsc-Medium.otf \
  --size 24 --bpp 4 --format lvgl --no-compress \
  --symbols "..." --output src/font_ui24.c
```

生成文件：

- `src/font_ui24.c` — 24px 主字体
- `src/font_ui16.c` — 16px 辅助字体
- `src/font_digits88.c` — 88px 翻牌数字（1bpp）
- `src/font_digits48.c` — 48px 数字（冒号和备用）

字体子集只包含当前界面和 12 个内置城市名、天气/风向/风力文案以及 AQI/跑步等级文案用到的字符；修改中文文案或添加城市时需要重新生成。仓库不包含 16MB 的原始 OTF 字体。

天气图标由 `tools/gen_weather_icons.py` 生成，运行时使用 10 个 48×48 A8 图标。字体许可证见 `LICENSES/` 和 [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)。

## 串口命令

以 115200 打开串口，固件支持：

```text
page
open home|clock|llm|wifi|settings|display|about
next prev ok back lok lback
wifi <ssid> <pass>
scan
llm
forget
status
weather
wstatus
sleep <sec>
shot
```

`shot` 输出 240 行 × 320 个十六进制字符的 4-bit 灰度帧：

```text
[shot]
<240 hex rows...>
[end]
```

`[llm] fetched ...`、`[weather] fetched ...` 等日志可能与截帧数据交错；解析时先剔除日志，再拼接十六进制。`weather` 立即请求刷新天气，`wstatus` 打印当前天气快照。

串口调试可使用 `screen` 或任意串口工具；上传前请关闭占用串口的程序。

## 目录结构

```text
ESP32_UI_LVGL/
├── ESP32_UI_LVGL.ino       TFT/LVGL、编码器/按键、自动休眠、串口调试
├── src/
│   ├── ui.h / ui.cpp       页面、时钟/天气、LLM、WiFi、设置
│   ├── net.h / net.cpp     WiFi、NTP、LLM/天气后台任务
│   ├── net_config.h.example  连接配置模板
│   ├── llm_data.h          LLM 快照结构
│   ├── font_*.c            生成的 4bpp 中文字体与数字字体
│   ├── weather_icons.*     天气图标
├── server/
│   ├── llm_api.py          Prometheus + Open-Meteo 只读 API
│   ├── frpc.example.toml   FRP HTTP 代理示例
│   └── README.md
├── config/
│   ├── TFT_eSPI_User_Setup.h
│   └── lv_conf.h
├── tools/
│   └── gen_weather_icons.py
├── preview/                通用页面截图
├── LICENSES/
├── THIRD_PARTY_NOTICES.md
└── README.md
```

## 实现说明

- LVGL 8.4 静态帧缓冲，屏幕原生 320×240，直接输出 1:1 像素。
- Home 只保留 4 张卡；无线网络入口位于设置中。
- 反色在 flush 回调中对 RGB565 像素取反，并同步反转用于串口截图的 4-bit 缓存。
- 时钟翻牌动画使用对象高度裁剪模拟折叠，不增加帧素材或大幅增加内存。
- 设置页仅保留亮度、无线网络、城市、显示、重置 5 项；没有声音/振动硬件相关设置。
- 天气/时钟页面不显示 NTP、WiFi 状态和返回提示，尽量把 320×240 空间用于核心信息。
- 跑步指数由服务端统一计算，ESP32 只显示结果，避免两端公式漂移。
