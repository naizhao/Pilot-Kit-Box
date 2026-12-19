# Waveshare ESP32-P4-WIFI6-Touch-LCD-4.3 — 集成说明

英文版：[`ESP32-P4-WIFI6-Touch-LCD-4.3-wiki.md`](ESP32-P4-WIFI6-Touch-LCD-4.3-wiki.md)

这是 Pilot Kit 对整机所用显示屏模块的集成说明：从官方原理图读出的引脚定义、固件依赖的事实，以及弃用早期 2.4 寸载板时各信号的处理方式。厂商文档不在本仓分发，请用下面的官方链接。

## 官方资料

- 文档（硬件说明、FAQ）：<https://docs.waveshare.com/ESP32-P4-WIFI6-Touch-LCD-4.3>
- 资料下载（Rev1.2 原理图、尺寸图、STEP 模型）：<https://docs.waveshare.com/ESP32-P4-WIFI6-Touch-LCD-4.3/Resources-And-Documents>
- 产品页：<https://www.waveshare.com/esp32-p4-wifi6-touch-lcd-4.3.htm>
- 官方例程仓库：<https://github.com/waveshareteam/ESP32-P4-WIFI6-Touch-LCD-4.3>
- 器件手册，由发布方托管：ST7701 显示驱动 <https://www.crystalfontz.com/controllers/uploaded/ST7701.pdf>，GT911 触摸控制器 <https://files.waveshare.com/wiki/common/GT911_EN_Datasheet.pdf>

## Pilot Kit 用到的模块事实

- 屏幕：4.3 寸电容触摸 IPS，**480 × 800**。
- 尺寸：盖板 114.4 × 66.8 mm，可视区 94.4 × 56.96 mm，整体厚 11.15 mm，4 个 M2.5 安装孔，孔距 92 × 50 mm。
- Wi-Fi 6 / 蓝牙 5（LE）由板上的 ESP32-C6-MINI-1 模组通过 SDIO 提供。
- 按键：POWER（长按 2 秒关机，短按开机）、BOOT（复位时长按进入下载模式）、RESET。
- 接口：Type-C `USB TO UART`（供电、烧录、串口日志）、Type-C `USB OTG`（USB 2.0 High Speed）、TF 卡槽（SDIO 3.0）、MX1.25 3.7 V 锂电池接口、给 ESP32-C6 烧录用的 2.54 mm 4 焊盘排针。

以上来自官方硬件说明，完整清单见上面的文档链接。

## 引脚定义（来自官方 Rev1.2 原理图的“4.3inch Display”块）

原理图上，显示和触摸信号都经 0R 电阻跳线接到 P4 的 GPIO：

| 网络 | 跳线电阻 | ESP32-P4 GPIO | 说明 |
|---|---|---|---|
| `ESP_I2C_SCL` / `TP_SCL` | 直连 | **GPIO8** | 与板上编解码器共用同一条 I²C 总线 |
| `ESP_I2C_SDA` / `TP_SDA` | 直连 | **GPIO7** | 同上 |
| `RESET`（LCD 复位） | R60 = 0R | **GPIO27** | 该网络另有 R102 = 10K 下拉到地 |
| `BL_EN`（背光使能） | R32 = 0R | **GPIO33** | AP3032 的 EN 脚，已有 R57 = 100K 上拉到 Core_5V，默认使能 |
| `TP_RST`（触摸复位） | R37 = 0R | **GPIO23** | |
| `TP_INT`（触摸中断） | R35 = **NC/0R，默认不贴** | GPIO2（贴上才连通） | 同时引到测试点 TP2 |
| `LCD_BL_PWM`（背光调光） | R43 = 0R | **GPIO26** | 经 R42 = 10K 注入 AP3032 的 FB 节点 |

> **背光调光是“注入 FB”的方式，不是直接开关 LED。** 官方 BSP 给 LEDC 通道配了 `.flags = {.output_invert = 1}`，即占空比越高、引脚实际输出越低、屏幕越亮。自己写驱动时必须带上这个反相，否则亮度曲线是反的。
>
> **`TP_INT` 默认断开**，所以官方 BSP 把 `BSP_LCD_TOUCH_INT` 设成 `GPIO_NUM_NC`，触摸只能轮询。要用中断必须自己贴上 R35。

显示屏 FPC 连接器 P2（0.5mm 间距 30PIN，后翻式，2.0H）：

| 引脚 | 网络 | 引脚 | 网络 |
|---|---|---|---|
| 1 | VLED- | 21 | VCC_1.8V / IOVCC |
| 2 | VLED+ | 22 | TE |
| 4 | ESP_3V3 | 23 | RESET |
| 6 / 7 | DSI_D0_P / DSI_D0_N | 25 | TP_RST |
| 9 / 10 | DSI_D1_P / DSI_D1_N | 26 | TP_SDA |
| 12 / 13 | DSI_CLK_P / DSI_CLK_N | 27 | TP_SCL |
| | | 28 | TP_INT |
| | | 29 | ESP_3V3 / TP_VDD |

其余板载资源的引脚（来自官方 BSP 头文件 `bsp/esp32_p4_wifi6_touch_lcd_4_3.h`）：

| 功能 | GPIO |
|---|---|
| I2S SCLK / MCLK / LCLK / DOUT / DSIN | 12 / 13 / 10 / 9 / 11 |
| 功放使能 `BSP_POWER_AMP_IO` | 53 |
| SD D0–D3 / CMD / CLK | 39 / 40 / 41 / 42 / 44 / 43 |

## 屏幕参数（来自官方 BSP）

驱动 IC 是 **ST7701**（BSP 依赖 `espressif/esp_lcd_st7701`），走 MIPI-DSI：

| 参数 | 取值 |
|---|---|
| 分辨率 | 480（H）× 800（V） |
| MIPI-DSI 数据 lane 数 | 2 |
| Lane 速率 | 500 Mbps |
| DPI 像素时钟 | 30 MHz |
| 像素格式 | RGB565（16bpp），可选 RGB888 |
| hsync 后沿 / 脉宽 / 前沿 | 42 / 12 / 42 |
| vsync 后沿 / 脉宽 / 前沿 | 2 / 8 / 60 |
| DSI PHY 供电 | LDO_VO3 第 3 通道，2500 mV |
| DBI 命令位宽 | 命令 8 bit / 参数 8 bit |

厂商专用的初始化序列（`0xFF` 页切换、`0xB0/0xB1` gamma、`0xC0~0xCC` 等）在官方仓库里，即 `examples/esp-idf/08_lvgl_demo_v9/components/esp32_p4_wifi6_touch_lcd_4_3/esp32_p4_wifi6_touch_lcd_4_3.c` 中的 `vendor_specific_init_default[]`。

## 触摸（GT911）

- I²C 总线与编解码器及其它 I²C 从设备共用：SCL = GPIO8，SDA = GPIO7。
- 地址：官方 BSP 先探测 **0x5D**（`ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS`），失败再试 **0x14**（`..._ADDRESS_BACKUP`）。这块板上两个地址都可能出现，所以必须探测。
- 复位：GPIO23；中断：默认 NC（见上）。
- 坐标上报格式、状态寄存器 `0x814E`，以及带校验和的配置区 `0x8047–0x80FE`，见 GT911 的官方文档。

## 迁移说明（详见 `board_pinout-zh_CN.md`）

下表列出弃用早期 2.4 寸载板时发生变化的信号在当前板子上的处理方式。

| GPIO | 2.4 寸载板上的用途 | Rev1.2 板上用途 | 当前处理 |
|---|---|---|---|
| 7 / 8 | I²C0（BNO085） | GT911 + 音频 + 摄像头共用 I²C | BNO085/BMP388 继续共用，地址不冲突 |
| 20 | BNO085 INT | BAT_ADC，且没有引到 J3 | BNO085 INT 改到 GPIO34（J3-28，载板网络 `IMU_INT`）；固件仍用轮询 |
| 23 | DOWN 键 | TP_RST | 四按键任务不使用 |
| 26 | TARE 键 | LCD_BL_PWM | 压坡功能在触摸界面里 |
| 27 | BMP388 INT | LCD RESET | BMP388 INT 改到 GPIO31（J3-24，载板网络 `BARO_INT`）；固件仍用轮询 |
| 33 | GPS RX | BL_EN | GPS 在 P4 侧的 RX 改到 GPIO51（GPIO33 未被占用）；GPIO50 留给 PPS |

模块上几个容易混淆的接口：

- H1：`USB TO UART` 的 Type-C，用于 P4 烧录和串口日志。
- H2：P4 原生 USB 2.0 HS OTG 的 Type-C，与 J3-25/27 同网络。
- P1：C6 的 `TX RX IO9 GND` UART 下载排针，不是 USB。
- H4：喇叭接口，不是 C6 调试口。

## J3 上的信号命名

`GPS_RX` / `GPS_TX` 是**载板 PCB 的网络名**，采用模块视角：`GPS_RX`（GPIO49）是 GPS 模块的 RX，也就是 **P4 的 TX**；`GPS_TX`（GPIO51）是 GPS 模块的 TX，也就是 **P4 的 RX**。`board_pinout-zh_CN.md` 和固件常量统一采用 P4 视角，两者方向相反，不要混用。

| 信号 | GPIO | J3 引脚 |
|---|---|---|
| IMU_RST | GPIO28 | 16 |
| GPS_RX（P4 TX） | GPIO49 | 32 |
| GPS_PPS | GPIO50 | 34 |
| GPS_TX（P4 RX） | GPIO51 | 36 |
