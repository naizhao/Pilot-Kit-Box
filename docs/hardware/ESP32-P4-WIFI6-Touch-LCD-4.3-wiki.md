# Waveshare ESP32-P4-WIFI6-Touch-LCD-4.3 — Integration Notes

Chinese version: [`ESP32-P4-WIFI6-Touch-LCD-4.3-wiki-zh_CN.md`](ESP32-P4-WIFI6-Touch-LCD-4.3-wiki-zh_CN.md)

These are Pilot Kit's integration notes for the display module the box is built around: pin assignments read from the official schematic, the facts the firmware depends on, and how the signals that changed were handled when moving away from the earlier 2.4-inch carrier. Vendor documents are not redistributed in this repository; use the official links below.

## Official Resources

- Documentation (hardware description, FAQ): <https://docs.waveshare.com/ESP32-P4-WIFI6-Touch-LCD-4.3>
- Resources and documents (schematic Rev1.2, dimension drawing, STEP model): <https://docs.waveshare.com/ESP32-P4-WIFI6-Touch-LCD-4.3/Resources-And-Documents>
- Product page: <https://www.waveshare.com/esp32-p4-wifi6-touch-lcd-4.3.htm>
- Official example repository: <https://github.com/waveshareteam/ESP32-P4-WIFI6-Touch-LCD-4.3>
- Component datasheets, hosted by their publishers: ST7701 display driver <https://www.crystalfontz.com/controllers/uploaded/ST7701.pdf>, GT911 touch controller <https://files.waveshare.com/wiki/common/GT911_EN_Datasheet.pdf>

## Module Facts Used by Pilot Kit

- Display: 4.3 inch capacitive touch IPS, **480 × 800**.
- Dimensions: cover plate 114.4 × 66.8 mm, active area 94.4 × 56.96 mm, overall thickness 11.15 mm, 4 × M2.5 mounting holes with 92 × 50 mm spacing.
- Wi-Fi 6 / Bluetooth 5 (LE) comes from an onboard ESP32-C6-MINI-1 module on SDIO.
- Buttons: POWER (hold 2 s to power off, short press to power on), BOOT (hold during reset to enter download mode), RESET.
- Connectors: Type-C `USB TO UART` (power, flashing, serial logging), Type-C `USB OTG` (USB 2.0 High Speed), TF card slot (SDIO 3.0), MX1.25 3.7 V lithium battery connector, 2.54 mm 4-pin pads for flashing the ESP32-C6.

These come from the official hardware description; follow the documentation link above for the full list.

## Pin Definitions (from the official schematic Rev1.2, "4.3inch Display" block)

In the schematic, all display and touch signals are jumpered to the P4 GPIOs via 0R resistors:

| Net | Jumper Resistor | ESP32-P4 GPIO | Notes |
|---|---|---|---|
| `ESP_I2C_SCL` / `TP_SCL` | direct connection | **GPIO8** | shares the same I²C bus with the onboard codec |
| `ESP_I2C_SDA` / `TP_SDA` | direct connection | **GPIO7** | same as above |
| `RESET` (LCD reset) | R60 = 0R | **GPIO27** | this net also has R102 = 10K pull-down to GND |
| `BL_EN` (backlight enable) | R32 = 0R | **GPIO33** | EN pin of the AP3032, already has R57 = 100K pull-up to Core_5V, enabled by default |
| `TP_RST` (touch reset) | R37 = 0R | **GPIO23** | |
| `TP_INT` (touch interrupt) | R35 = **NC/0R, not populated by default** | GPIO2 (connected only if populated) | also routed to test point TP2 |
| `LCD_BL_PWM` (backlight dimming) | R43 = 0R | **GPIO26** | injected into the AP3032 FB node via R42 = 10K |

> **Backlight dimming is the "inject into FB" style, not direct LED switching.** The official BSP configures the LEDC channel with `.flags = {.output_invert = 1}`, i.e. higher duty → lower actual pin output → brighter. If you write your own driver you must include this inversion, otherwise the brightness curve is reversed.
>
> **`TP_INT` is disconnected by default**, which is why the official BSP sets `BSP_LCD_TOUCH_INT = GPIO_NUM_NC` and touch can only be polled. To use an interrupt you must populate R35 yourself.

Display FPC connector P2 (0.5mm pitch 30PIN, rear flip type, 2.0H):

| Pin | Net | Pin | Net |
|---|---|---|---|
| 1 | VLED- | 21 | VCC_1.8V / IOVCC |
| 2 | VLED+ | 22 | TE |
| 4 | ESP_3V3 | 23 | RESET |
| 6 / 7 | DSI_D0_P / DSI_D0_N | 25 | TP_RST |
| 9 / 10 | DSI_D1_P / DSI_D1_N | 26 | TP_SDA |
| 12 / 13 | DSI_CLK_P / DSI_CLK_N | 27 | TP_SCL |
| | | 28 | TP_INT |
| | | 29 | ESP_3V3 / TP_VDD |

Remaining onboard resource pins (from the official BSP header `bsp/esp32_p4_wifi6_touch_lcd_4_3.h`):

| Function | GPIO |
|---|---|
| I2S SCLK / MCLK / LCLK / DOUT / DSIN | 12 / 13 / 10 / 9 / 11 |
| Power amp enable `BSP_POWER_AMP_IO` | 53 |
| SD D0–D3 / CMD / CLK | 39 / 40 / 41 / 42 / 44 / 43 |

## Panel Parameters (from the official BSP)

The driver IC is **ST7701** (the BSP depends on `espressif/esp_lcd_st7701`), connected via MIPI-DSI:

| Parameter | Value |
|---|---|
| Resolution | 480 (H) × 800 (V) |
| Number of MIPI-DSI data lanes | 2 |
| Lane bit rate | 500 Mbps |
| DPI pixel clock | 30 MHz |
| Pixel format | RGB565 (16bpp), RGB888 optional |
| hsync back / pulse / front porch | 42 / 12 / 42 |
| vsync back / pulse / front porch | 2 / 8 / 60 |
| DSI PHY power supply | LDO_VO3 channel 3, 2500 mV |
| DBI command bit width | cmd 8 bit / param 8 bit |

The vendor-specific initialization sequence (`0xFF` page switching, `0xB0/0xB1` gamma, `0xC0~0xCC` and so on) lives in the official repository, in `vendor_specific_init_default[]` in `examples/esp-idf/08_lvgl_demo_v9/components/esp32_p4_wifi6_touch_lcd_4_3/esp32_p4_wifi6_touch_lcd_4_3.c`.

## Touch (GT911)

- The I²C bus is shared with the codec and other I²C slaves: SCL = GPIO8, SDA = GPIO7.
- Address: the official BSP probes **0x5D** first (`ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS`), falling back to **0x14** (`..._ADDRESS_BACKUP`). Either address can occur on this board, so probing is mandatory.
- Reset: GPIO23; interrupt: NC by default (see above).
- Coordinate report format, the status register `0x814E`, and the config area `0x8047–0x80FE` with its checksum are described in the GT911 documentation.

## Migration Notes (see `board_pinout.md`)

The table lists how the signals that changed when moving away from the earlier 2.4-inch carrier are handled on the current board.

| GPIO | 2.4-inch Carrier Use | Rev1.2 Onboard Use | Current Handling |
|---|---|---|---|
| 7 / 8 | I²C0 (BNO085) | GT911 + audio + camera shared I²C | BNO085/BMP388 continue to share, no address conflict |
| 20 | BNO085 INT | BAT_ADC, and not broken out on J3 | BNO085 INT moved to GPIO34 (J3-28, carrier board net `IMU_INT`); firmware still polls |
| 23 | DOWN button | TP_RST | four-button task not used |
| 26 | TARE button | LCD_BL_PWM | leveling lives in the touch UI |
| 27 | BMP388 INT | LCD RESET | BMP388 INT moved to GPIO31 (J3-24, carrier board net `BARO_INT`); firmware still polls |
| 33 | GPS RX | BL_EN | GPS P4-side RX moved to GPIO51 (GPIO33 not occupied); GPIO50 reserved for PPS |

The connectors on the module that are easy to confuse:

- H1: the `USB TO UART` Type-C used for P4 flashing and serial logging.
- H2: the P4 native USB 2.0 HS OTG Type-C, on the same nets as J3-25/27.
- P1: the C6's `TX RX IO9 GND` UART download pin header, not USB.
- H4: the speaker connector, not a C6 debug header.

## Signal Naming on J3

`GPS_RX` / `GPS_TX` are **carrier board PCB net names** and use the module's perspective: `GPS_RX` (GPIO49) is the RX of the GPS module, i.e. the **P4's TX**; `GPS_TX` (GPIO51) is the TX of the GPS module, i.e. the **P4's RX**. `board_pinout.md` and the firmware constants consistently use the P4 perspective; the two directions are opposite, do not mix them.

| Signal | GPIO | J3 pin |
|---|---|---|
| IMU_RST | GPIO28 | 16 |
| GPS_RX (P4 TX) | GPIO49 | 32 |
| GPS_PPS | GPIO50 | 34 |
| GPS_TX (P4 RX) | GPIO51 | 36 |
