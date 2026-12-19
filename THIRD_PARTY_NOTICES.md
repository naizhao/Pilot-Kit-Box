# 第三方声明 / Third-Party Notices

本仓库包含第三方代码、字体和设计库。它们**不受**仓库根目录
[`LICENSE`](LICENSE)（AGPL-3.0-only）或 [`hardware/LICENSE`](hardware/LICENSE)
（CC BY-NC-SA 4.0）的约束，而适用下列各自的原始许可。

本文件按“随源码分发的第三方内容 / 构建期依赖 / 设计库 / 独立实现说明”
四类整理。新增第三方内容时请同步更新本文件。

---

## 1. 随源码分发的第三方代码

### 1.1 Mode-S 解码器 — BSD-3-Clause

文件：

- `firmware/main/mode_s.c`
- `firmware/main/mode_s.h`

来源链：`antirez/Malcolm-Robb dump1090` → `naizhao/esp32-rtl-sdr` →
本仓库（2026-09-05 复制到 `firmware/main/`）。

```
Copyright (c) 2012, Salvatore Sanfilippo <antirez@gmail.com>
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice,
   this list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the distribution.
3. Neither the name of the copyright holder nor the names of its
   contributors may be used to endorse or promote products derived from
   this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.
```

BSD-3-Clause 与 AGPL-3.0 兼容：保留上述声明后，本仓库可以整体按
AGPL-3.0-only 分发。

### 1.2 LodePNG — zlib License

文件：

- `firmware/main/third_party/pk_lodepng.c`
- `firmware/main/third_party/pk_lodepng.h`

上游：<https://github.com/lvandeve/lodepng>，版本 20260119。
本仓库仅裁减编译开关（`LODEPNG_NO_COMPILE_*`），源码逻辑未修改。

```
LodePNG version 20260119

Copyright (c) 2005-2026 Lode Vandevenne

This software is provided 'as-is', without any express or implied
warranty. In no event will the authors be held liable for any damages
arising from the use of this software.

Permission is granted to anyone to use this software for any purpose,
including commercial applications, and to alter it and redistribute it
freely, subject to the following restrictions:

    1. The origin of this software must not be misrepresented; you must not
    claim that you wrote the original software. If you use this software
    in a product, an acknowledgment in the product documentation would be
    appreciated but is not required.

    2. Altered source versions must be plainly marked as such, and must not be
    misrepresented as being the original software.

    3. This notice may not be removed or altered from any source
    distribution.
```

zlib 许可与 AGPL-3.0 兼容。

### 1.3 miniz tinfl — The Unlicense

文件：

- `firmware/main/third_party/pk_tinfl.c`
- `firmware/main/third_party/pk_tinfl.h`

上游：<https://github.com/richgel999/miniz>。本仓库取 `miniz_tinfl.h` /
`miniz_tinfl.c` / `miniz_common.h` 精简合并，与 ESP-IDF `esp_rom` 使用的
Unlicense 分支一致。

```
This is free and unencumbered software released into the public domain.

Anyone is free to copy, modify, publish, use, compile, sell, or
distribute this software, either in source code form or as a compiled
binary, for any purpose, commercial or non-commercial, and by any means.

For more information, please refer to <http://unlicense.org/>
```

### 1.4 Espressif LCD 组件 — Apache-2.0

| 目录 | 上游 | 许可 |
|---|---|---|
| `firmware/components/esp_lcd_st7701/` | Espressif Systems `esp_lcd_st7701` v2.0.2 | Apache-2.0 |
| `firmware/components/lcd_tk024f3036/` | Espressif Systems | Apache-2.0 |

`firmware/components/esp_lcd_st7701/license.txt` 是 Apache-2.0 完整条款。
`esp_lcd_st7701` 的 RGB 兼容实现有一处本地修改（把日志调用移到 `free()`
之前），已在 `firmware/main/idf_component.yml` 注明。

Apache-2.0 与 AGPL-3.0 兼容（Apache-2.0 的专利条款可与 GPLv3 组合）。

### 1.5 本项目自研组件

以下组件为本项目原创，随软件部分按 AGPL-3.0-only 授权：

- `firmware/components/adsb_link_codec/`
- `firmware/components/rp_cc13xx_codec/`

---

## 2. 字体

字体文件位于 `firmware/assets/fonts/`，各自的完整许可文本同目录。

| 文件 | 许可 | 版权与保留名 | 许可全文 |
|---|---|---|---|
| `NotoSansSC-VariableFont_wght.ttf` | SIL OFL 1.1 | Copyright 2014-2021 Adobe，保留字体名 “Source” | `OFL-NotoSansSC.txt` |
| `MPLUS2-VariableFont_wght.ttf` | SIL OFL 1.1 | 见许可文件 | `OFL-MPLUS2.txt` |
| `B612Mono-Regular.ttf` / `B612Mono-Bold.ttf` | SIL OFL 1.1 | 见许可文件 | `OFL-B612.txt` |
| `MaterialSymbolsRounded.ttf` | Apache-2.0 | Google LLC | `LICENSE-MaterialSymbols.txt` |

### OFL 的注意事项

- 固件中的字体是**按 i18n 目录子集化后的修改版**，不是原始字体文件；
- `OFL-NotoSansSC.txt` 声明了保留字体名 “Source”。按 OFL 1.1 第 3 条，
  修改版**不得使用保留字体名**。生成流程
  （`firmware/scripts/gen_i18n_assets.py`、`gen_lv_font.py`）输出的字体
  必须使用不包含保留名的内部名称，发布前需核对；
- OFL 允许把字体嵌入软件一并分发，不要求软件本身采用 OFL。

---

## 3. 构建期依赖（不随本仓库源码分发）

以下组件由 ESP-IDF Component Manager 在构建时下载，或由 CMake
`FetchContent` 拉取，不存储在版本库中。

### 3.1 ESP-IDF 与组件

| 组件 | 版本 | 许可 |
|---|---|---|
| ESP-IDF (`idf`) | 6.0.1 | Apache-2.0 |
| `espressif/esp_hosted` | 2.12.7（精确锁定） | Apache-2.0 |
| `espressif/esp_wifi_remote` | — | Apache-2.0 |
| `espressif/wifi_remote_over_eppp` | — | Apache-2.0 |
| `espressif/eppp_link` | 1.1.6 | Apache-2.0 |
| `espressif/esp_serial_slave_link` | — | Apache-2.0 |
| `espressif/esp_codec_dev` | 1.5.9（精确锁定） | Apache-2.0 |
| `espressif/esp_lcd_touch` | — | Apache-2.0 |
| `espressif/esp_lcd_touch_gt911` | ~1.1.0 | Apache-2.0 |
| `espressif/cmake_utilities` | 0.5.3 | Apache-2.0 |
| `joltwallet/littlefs` | ^1.16.0 | MIT |
| `lvgl/lvgl` | ~9.5.0 | MIT |

### 3.2 仿真器

`sim/CMakeLists.txt` 通过 `FetchContent` 拉取 LVGL v9.5.0（MIT）。
仿真器不链接 ESP-IDF 之外的专有组件。

### 3.3 网页

`web/flasher/index.html` 在浏览器端从 `unpkg.com` 加载
`esp-web-tools@10`（Apache-2.0）。该依赖不随仓库分发，运行时由用户浏览器获取。

### 3.4 RP2040 / CC1312R 工具链

- RP2040 固件使用 **pico-sdk**（BSD-3-Clause）构建，SDK 不随本仓库分发。
- CC1312R 固件使用 **TI SimpleLink CC13xx/CC26xx SDK 8.33.00.16** 构建。
  SDK 不随本仓库分发，由 `firmware/cc1312r/prepare_ti_sdk.py` 从本地安装
  的 SDK 中提取链接所需的库。
- 仓库内包含预编译产物 `firmware/cc1312r/release/adsb978_cc13.bin`。该二进制
  由本项目源码构建，随软件部分按 AGPL-3.0-only 分发；其中链接的 TI 库文件
  仍受 TI SDK 许可约束。**二次分发前请自行核对 TI 的 SDK 许可条款。**

> 待办：TI SDK 对“以二进制形式分发链接了其库的固件”的具体要求，需要在
> 正式量产前由维护者核对 TI 的许可文本，并把结论补进本节。

---

## 4. 设计库

### 4.1 KiCad 官方库

`hardware/` 下的 KiCad 工程内嵌了 KiCad 官方库的符号与封装。

- 许可：CC BY-SA 4.0
- 例外条款：KiCad 库的例外明确允许**由这些库元件制造的产品**不受
  CC BY-SA 的相同方式共享要求约束；
- 这意味着：用本设计打出的板子不因 KiCad 库的许可而被“传染”。

### 4.2 其他工具与参考

| 项目 | 用途 | 许可 |
|---|---|---|
| `freerouting` | PCB 自动布线（开发期工具，不随仓库分发） | GPL-3.0 |
| KiCad | 原理图与 PCB 设计 | GPL-3.0 |
| OpenSCAD | 3D 结构建模 | GPL-2.0 |

这些工具只在设计阶段使用，其产物（Gerber、STL、KiCad 工程文件）不因此
成为 GPL 覆盖的作品。

---

## 5. 独立实现声明

### 5.1 UAT 解码器（`firmware/main/uat_decode.c`）

本仓库的 UAT（978 MHz）上下行解码器是独立实现。上游 `dump978` 使用
GPL-2.0，本项目**未复制其代码**：实现依据来自公开的 UAT 协议资料、
DO-282 标准参数、可观测的报文行为，以及公开数据集的测试向量。

相关事实与向量溯源记录在开发期内部的 `UAT-PROTOCOL-FACTS` 文档中
（不在公开仓库内）。若未来引入任何 GPL 代码，必须同步评估与 AGPL-3.0
的兼容性，并在本文件中登记。

### 5.2 ADS-B / Mode-S 解码

`firmware/main/mode_s.c` 与 `mode_s.h` 来自 BSD-3-Clause 的 dump1090
衍生代码，已在 §1.1 完整登记。其余 ADS-B 处理逻辑（CPR 解码、状态聚合、
链路编解码）为本项目独立实现。

### 5.3 外部参考资料（未复制代码）

`firmware/main/imu_task.c` 的 BNO085 驱动实现参考了以下公开资料，但未复制
其代码：

- Hillcrest / CEVA SH-2 Reference Manual（Sensor Hub Protocol）
- SparkFun `BNO080_Arduino_Library`（MIT）——仅作协议行为参考
- Bosch / Hillcrest BNO080 datasheet 1000-3251 rev 1.10

同类的协议参考还包括 dump1090 的公开算法说明（见 §1.1）与 GDL90 公开标准。
参考资料本身不构成衍生作品，相关实现按本项目许可发布。

---

## 6. 商标

“Pilot Kit” 及相关名称、Logo 为项目所有者的商标。上述任何第三方许可
均不授予商标使用权。第三方名称（Espressif、LVGL、KiCad、Adobe、Google
等）归各自权利人所有，仅用于事实性说明。

---

如发现本文件遗漏或错误的第三方声明，请提交 issue 或联系
<https://github.com/naizhao/Pilot-Kit-Box>。
