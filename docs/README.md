# Documentation Index

中文版：[`README-zh_CN.md`](README-zh_CN.md)

## Getting Started (Build & Flash a V5 Box)

| Document | Description |
|---|---|
| [`v5_quickstart-zh_CN.md`](v5_quickstart-zh_CN.md) | **V5 zero-to-flying guide (BOM, Assembly Assistant, Web Flasher 3-chip bring-up, SD card)** |
| [`../hardware/expansion-board-v5/BOM_V5.3_COMPLETE.md`](../hardware/expansion-board-v5/BOM_V5.3_COMPLETE.md) | **Complete V5.3 procurement BOM (all 315 PCB parts + peripherals)** |
| [`../hardware/expansion-board-v5/README.md`](../hardware/expansion-board-v5/README.md) | V5.3 fabrication specs, SMT files, placement map PDFs, and checklists |
| [`../3d-case/v5/README.md`](../3d-case/v5/README.md) | V5 3D-printed enclosure (Variant A/B guide, 3MF / STL / SCAD / STEP) |
| [`firmware_update.md`](firmware_update.md) | Web Flasher (V5/V4/V3), GitHub Releases, and V5 SD dual-slot OTA |
| [`hardware/c6_slave_firmware.md`](hardware/c6_slave_firmware.md) | First-time ESP32-C6 hosted slave firmware flashing |

## Development, Build & Data

| Document | Description |
|---|---|
| [`BUILD.md`](BUILD.md) | Building from source (`./firmware/build.sh`), RP2040 build, V5 recovery, and host tests |
| [`configuration.md`](configuration.md) | Kconfig / `sdkconfig` options |
| [`architecture.md`](architecture.md) | System tasks, dataflow, and module architecture |
| [`user_guide.md`](user_guide.md) | 4.3-inch touchscreen UI and operation guide |
| [`../datafiles/README.md`](../datafiles/README.md) | microSD offline vector maps (`.mbtiles`) and aviation data layout |
| [`database_maintenance.md`](database_maintenance.md) | Aviation and aircraft database maintenance |

## Protocols & APIs

| Document | Description |
|---|---|
| [`ble_protocol.md`](ble_protocol.md) | BLE GATT services and characteristics (GDL90, Airband, Instruments, Flight Plan) |
| [`instrument-control-api.md`](instrument-control-api.md) | Instrument control & telemetry API (QNH / IMU tare over BLE & Wi-Fi HTTP) |
| [`receiver-discovery.md`](receiver-discovery.md) | LAN receiver discovery (UDP 49190 PKD1/PKD2 + mDNS) |
| [`airband-scan-api.md`](airband-scan-api.md) | Airband scanner HTTP API |
| [`../firmware/PROTOCOL_P4_RP2040_UART.md`](../firmware/PROTOCOL_P4_RP2040_UART.md) | ESP32-P4 ↔ RP2040 UART link protocol |

## Hardware Generations

| Document | Description |
|---|---|
| [`hardware/README.md`](hardware/README.md) | Host carrier board hardware docs |
| [`hardware/board_pinout.md`](hardware/board_pinout.md) | Waveshare ESP32-P4 4.3" carrier board pinout |
| [`../hardware/expansion-board-v4/README.md`](../hardware/expansion-board-v4/README.md) | V4 expansion board (with KiCad sources & fab packages) |
| [`../hardware/expansion-board-v3/README.md`](../hardware/expansion-board-v3/README.md) | V3 expansion board (archived) |
| [`../hardware/expansion-board-v2/README.md`](../hardware/expansion-board-v2/README.md) | V2 expansion board (archived) |
| [`../hardware/expansion-board-v1/README.md`](../hardware/expansion-board-v1/README.md) | V1 carrier board (archived) |
