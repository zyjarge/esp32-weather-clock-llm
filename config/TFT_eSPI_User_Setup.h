// =============================================================================
//  TFT_eSPI User_Setup.h —— 针对「2.4寸 TFT彩屏 + EC11旋转编码器模块」
//
//  ★ 当前板卡：ESP32-S3 N16R8（16MB Flash + 8MB OPI PSRAM，双 Type-C，
//    丝印为 ESP32-S3 N16R8 模组 + U.FL 座；black PCB）
//    Arduino 板型选 "ESP32S3 Dev Module"，
//    Flash Size = 16MB，PSRAM = OPI PSRAM，Partition Scheme 用默认即可
//
//  模块：ST7789 驱动 / 320x240 / SPI / 不带触摸 / 12 pin 排针 (JP1)
//        排针上还有一个 EC11 旋转编码器(A/B/PUSH) 和一个独立按键(K0)
//
//  ★★ VCC 必须接 ESP32 的 3V3，不能接 5V ★★
//     （模块上编码器 A/B、PUSH、K0 的 10K 上拉都接到模块 VCC，
//       喂 5V 会把 5V 灌进 ESP32-S3 的 GPIO —— S3 的 IO 不耐 5V）
//
//  ⚠️ ESP32-S3 请避开这些脚：0/3/45/46（strapping）、19/20（原生 USB D-/D+）、
//     43/44（UART0）、35-37（OPI PSRAM 占用）、48（板载 RGB）、26-32（内部 Flash）
//     模块上编码器 A/B、编码器按键 PUSH、独立按键 K0 都是通过 10K 电阻上拉到
//     模块 VCC 的。如果 VCC 喂 5V，这 4 根线会被拉到 5V，而 ESP32 的 GPIO
//     不耐 5V —— 会直接烧 IO。
//     （信号侧是安全的：ST7789 模块自带 LDO + 电平转换，3.3V MCU 信号直接可用）
//
//  用法：
//   macOS  : ~/Documents/Arduino/libraries/TFT_eSPI/User_Setup.h
//   Windows: C:\Users\<你>\Documents\Arduino\libraries\TFT_eSPI\User_Setup.h
//   → 直接用本文件覆盖原 User_Setup.h
//   → PlatformIO 用户不要改库目录，用 build_flags 引入（见 README）
// =============================================================================

// ---------- 驱动 / 面板 ----------
#define ST7789_DRIVER            // ★ 本模块是 ST7789

// ★ ESP32-S3 必加：TFT_eSPI 2.5.43 在 ESP32-S3 + 新 SDK 上 FSPI=0 会让
//   SPI_PORT 算出寄存器地址 0x10 → StoreProhibited 崩溃。
//   定义 USE_FSPI_PORT 后 SPI_PORT=2，寄存器地址才对。
#define USE_FSPI_PORT

// ★ 本模块的 ST7789 需要关闭反相：默认 ST7789_DRIVER 会发 INVON，
//   导致黑/白互换、颜色发反（实测：黑底变白底、绿边框变红/品红）。
#define TFT_INVERSION_OFF
#define TFT_WIDTH  240          // 面板原生竖屏宽度
#define TFT_HEIGHT 320          // 面板原生竖屏高度
// 若画面整体偏移 / 转了 180°，换用 ST7789_2_DRIVER 再试

// ---------- TFT SPI 引脚（走 VSPI，避开 GPIO12 这个 strapping 雷区） ----------
#define TFT_SCLK 12             // JP1 pin 3  SCL   (S3 的 FSPI SCK 默认脚)
#define TFT_MOSI 11             // JP1 pin 4  SDA   (S3 的 FSPI D 默认脚)
#define TFT_MISO 13             // 本模块没有 MISO 脚，留着不用 (S3 FSPI Q 默认脚)
#define TFT_DC   4              // JP1 pin 6  DC
#define TFT_CS   10             // JP1 pin 7  CS    (S3 FSPI CS0 默认脚)
#define TFT_RST  5              // JP1 pin 5  RES

// ---------- 背光 ----------
// 本模块 BLK 是【高电平点亮】(Q1 SS8050 NPN, 基极经 R2 1K 来自 BLK, R3 10K 上拉到 VCC)
// 且悬空时默认全开。
// 想让 TFT_eSPI 管背光就把下面两行打开（见 README 的"背光"小节）；
// 默认不定义 TFT_BL = 让模块默认全开，最省事。
// #define TFT_BL      6       // JP1 pin 8  BLK（当前未接，悬空=默认背光全亮）
// #define TFT_BACKLIGHT_ON HIGH // ← 注意本模块是高有效，不是常见的 LOW

// ---------- 触摸 ----------
// 本模块不带触摸，不用管

// ---------- 旋转 ----------
// 0/2 = 竖屏 240x320, 1/3 = 横屏 320x240
// 翻页时钟建议用横屏(1 或 3)，数字排布更宽裕
#define TFT_ROTATION 1

// ---------- SPI 速度 ----------
#define SPI_FREQUENCY        27000000   // ★ 先用 27 MHz 跑通，稳定后改成 40000000
#define SPI_READ_FREQUENCY   16000000   // 本模块没有 MISO，其实用不到

// ---------- 字体 ----------
// 只加载需要的，别把 flash 塞满
#define LOAD_GLCD    1   // 8px
#define LOAD_FONT2   1   // 16px
#define LOAD_FONT4   1   // 26px
#define LOAD_FONT6   1   // 48px
#define LOAD_FONT7   1   // 48px 7段  ← 最像机场翻页牌
#define LOAD_FONT8   1   // 75px
#define LOAD_FONT8N  0
#define LOAD_GFXFF   0   // FreeFonts（需要额外下载库）
#define SMOOTH_FONT  0
#define LOAD_X11     0
