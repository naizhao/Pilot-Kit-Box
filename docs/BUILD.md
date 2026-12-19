# Building & Flashing Firmware from Source

中文版：[`BUILD-zh_CN.md`](BUILD-zh_CN.md)

> 💡 **Just want to flash a working box without installing toolchains?** Use the **[Web Flasher (updater.pilotkit.app)](https://updater.pilotkit.app/)** or download prebuilt binaries from [GitHub Releases](https://github.com/naizhao/Pilot-Kit-Box/releases), and follow [`docs/v5_quickstart-zh_CN.md`](v5_quickstart-zh_CN.md).

---

## 1. Prerequisites

### ESP32-P4 Main Firmware (ESP-IDF v6.0.1)

```bash
curl -L https://dl.espressif.com/dl/eim/eim-installer.sh | bash
```

> ⚠️ **Always use `./firmware/build.sh` — never invoke raw `idf.py` directly.** `firmware/CMakeLists.txt` enforces `PK_BUILD_WRAPPER=1` and `ESP_IDF_VERSION=6.0` to prevent silent ESP-Hosted degradation or accidental cross-generation flashing.

### RP2040 Coprocessor Firmware (Optional)

Requires `cmake >= 3.16` and `arm-none-eabi-gcc` with newlib and libstdc++ (Pico SDK / TinyUSB / picotool are fetched automatically via pinned CMake `FetchContent` tarballs):
- **macOS**: `brew install --cask gcc-arm-embedded`
- **Ubuntu / Debian**: `sudo apt-get install gcc-arm-none-eabi libnewlib-arm-none-eabi libstdc++-arm-none-eabi-newlib`

---

## 2. Clone & Build ESP32-P4 Firmware

```bash
git clone --recursive https://github.com/naizhao/Pilot-Kit-Box.git
cd Pilot-Kit-Box

# Default target: V5 expansion board (outputs to firmware/build_v5/)
./firmware/build.sh env
./firmware/build.sh build
./firmware/build.sh flash monitor

# Explicit overrides for legacy boards (V4 / V3)
./firmware/build.sh v4 build
./firmware/build.sh v3 build

# Enclosure-closed J4 USB recovery for V5
./firmware/build.sh rescue-v5
```

---

## 3. Build RP2040 1090 Coprocessor Firmware

```bash
# V5 (outputs firmware/rp2040/build_v5/adsb1090.uf2 and adsb1090.bin)
PK_RF_FRONTEND=v5 PK_FW_BUILD_NUMBER=1 ./firmware/rp2040/build.sh

# V4 (outputs firmware/rp2040/build/adsb1090.uf2)
./firmware/rp2040/build.sh
```

---

## 4. Prepare a V5 SD Maintenance Bundle (P4 + RP2040 + CC1312R)

```bash
python3 tools/firmware_release/prepare_v5_sd_bundle.py \
  --p4-build-dir firmware/build_v5 \
  --rp-build-dir firmware/rp2040/build_v5 \
  --cc13-image firmware/cc1312r/release/adsb978_cc13.bin \
  --version v5.0.0 \
  --output /tmp/v5-sd-bundle
```

---

## 5. Run Host Unit Tests (No Hardware / No ESP-IDF Required)

```bash
python3 firmware/test/run_host_tests.py
python3 -m unittest discover -s tools/firmware_release -t . -q
```

---

## 6. ESP32-C6 Hosted Slave Firmware

Waveshare 4.3" boards usually ship pre-flashed; if Wi-Fi/BLE fails on a fresh board, flash the C6 slave once per [`docs/hardware/c6_slave_firmware.md`](hardware/c6_slave_firmware.md).
