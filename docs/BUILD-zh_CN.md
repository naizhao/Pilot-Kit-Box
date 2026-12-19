# 固件源码构建与烧录指南

English: [`BUILD.md`](BUILD.md)

> 💡 **如果你只是想装机玩盒子、不想改代码**：完全不需要安装编译环境！直接使用 **[烧板助手 updater.pilotkit.app](https://updater.pilotkit.app/)** 或前往 [GitHub Releases](https://github.com/naizhao/Pilot-Kit-Box/releases) 下载已编译好的固件，按 [`docs/v5_quickstart-zh_CN.md`](v5_quickstart-zh_CN.md) 几分钟即可点亮。

---

## 一、环境准备

### 1. ESP32-P4 主固件（ESP-IDF v6.0.1）

```bash
# macOS / Linux 安装 ESP-IDF v6.0.1
curl -L https://dl.espressif.com/dl/eim/eim-installer.sh | bash
```

> ⚠️ **必须使用 ESP-IDF v6.0.x**，且**严禁直接裸调 `idf.py`**！工程在 `firmware/CMakeLists.txt` 中设置了硬性门禁：裸调 `idf.py` 会丢失 `ESP_IDF_VERSION=6.0`（导致 ESP-Hosted 静默退化、Wi-Fi/BLE 失效）或把错板型刷进硬件。请统一使用包装脚本 **`./firmware/build.sh`**（内置完整环境变量自动兜底）。

### 2. RP2040 协处理器固件（可选，仅改动 1090 解调时需要）

需要 `cmake >= 3.16` 与带 newlib / libstdc++ 的 `arm-none-eabi-gcc`（Pico SDK / TinyUSB / picotool 由 CMake FetchContent 自动拉取校验）：
- **macOS**：`brew install --cask gcc-arm-embedded`（不要装无 newlib 的 formula 版）
- **Ubuntu / Debian**：`sudo apt-get install gcc-arm-none-eabi libnewlib-arm-none-eabi libstdc++-arm-none-eabi-newlib`

---

## 二、拉取源码与构建 ESP32-P4 固件

```bash
git clone --recursive https://github.com/naizhao/Pilot-Kit-Box.git
cd Pilot-Kit-Box
```

### 默认构建与烧录（V5 扩展板）

```bash
./firmware/build.sh env             # 检查自动探测到的 ESP-IDF 工具链环境
./firmware/build.sh build           # 构建 V5 固件（输出至 firmware/build_v5/）
./firmware/build.sh flash           # 自动识别 ESP32-P4 串口并拒绝误刷 RP2040
./firmware/build.sh flash monitor   # 烧录并打开串口日志
./firmware/build.sh -p <PORT> flash # 手动指定串口
```

### 显式构建旧板型（V4 / V3）

```bash
./firmware/build.sh v4 build
./firmware/build.sh v4 -p <PORT> flash

./firmware/build.sh v3 build
```

### V5 不拆机 J4 救砖

如果误操作把 USB 通道留在了 RP2040 侧导致电脑看不到 ESP32-P4 串口：

```bash
./firmware/build.sh rescue-v5
```

按终端提示断电再重新上电，脚本会在开机瞬间通过 `J4` 捕获 ESP32-P4 并刷回 V5 固件。

---

## 三、构建 RP2040 1090 接收机固件

```bash
# V5 扩展板（输出 firmware/rp2040/build_v5/adsb1090.uf2 与 adsb1090.bin）
PK_RF_FRONTEND=v5 PK_FW_BUILD_NUMBER=1 ./firmware/rp2040/build.sh

# V4 扩展板（输出 firmware/rp2040/build/adsb1090.uf2）
./firmware/rp2040/build.sh
```

脚本会在构建完成后自动运行栈预算门禁（`stack_budget_gate.py`）和 V5 自刷安全检查（`check_self_flash.py`），并输出产物 SHA-256。

---

## 四、生成 V5 标准 SD 升级包（含 P4 + RP2040 + CC1312R）

```bash
python3 tools/firmware_release/prepare_v5_sd_bundle.py \
  --p4-build-dir firmware/build_v5 \
  --rp-build-dir firmware/rp2040/build_v5 \
  --cc13-image firmware/cc1312r/release/adsb978_cc13.bin \
  --version v5.0.0 \
  --output /tmp/v5-sd-bundle
```

将输出目录内的 `update/` 与 `firmware/` 拷至 microSD 卡根目录，即可在盒子「设置 → 固件维护」完成 P4 双槽 OTA 与 RP2040/CC1312R 子固件升级。

---

## 五、运行免硬件单元测试（开发改代码必跑）

无需 ESP-IDF、无需开发板，本机直接运行全部主机测试与发布工具单测：

```bash
python3 firmware/test/run_host_tests.py
python3 -m unittest discover -s tools/firmware_release -t . -q
```

---

## 六、ESP32-C6 协处理器（Wi-Fi / BLE）

微雪载板通常已出厂预刷 ESP-Hosted slave；如果新板蓝牙/Wi-Fi 不工作，请按 [`docs/hardware/c6_slave_firmware-zh_CN.md`](hardware/c6_slave_firmware-zh_CN.md) 烧录一次。
