# 文档索引 / Documentation Index

English: [`README.md`](README.md)

## 新手装机与刷机（从这里开始）

| 文档 | 内容 |
|---|---|
| [`v5_quickstart-zh_CN.md`](v5_quickstart-zh_CN.md) | **V5 从零装机、贴片助手、烧板助手三芯片烧录与 SD 卡上手指南** |
| [`../hardware/expansion-board-v5/BOM_V5.3_COMPLETE.md`](../hardware/expansion-board-v5/BOM_V5.3_COMPLETE.md) | **V5.3 一站式完整采购清单（全 315 颗料 + 非 PCB 外围件）** |
| [`../hardware/expansion-board-v5/README.md`](../hardware/expansion-board-v5/README.md) | V5.3 制板参数、SMT 文件、位号装配图 PDF 与核对清单 |
| [`../3d-case/v5/README.md`](../3d-case/v5/README.md) | V5 3D 打印外壳（方案 A/B 选型、3MF / STL / SCAD / STEP） |
| [`firmware_update-zh_CN.md`](firmware_update-zh_CN.md) | 网页烧板助手（V5/V4/V3）、GitHub Releases 发布与 SD 双槽 OTA |
| [`hardware/c6_slave_firmware-zh_CN.md`](hardware/c6_slave_firmware-zh_CN.md) | 载板 ESP32-C6 Wi-Fi/BLE 协处理器首次烧录 |

## 开发、构建与数据

| 文档 | 内容 |
|---|---|
| [`BUILD-zh_CN.md`](BUILD-zh_CN.md) | 源码编译（`./firmware/build.sh`）、RP2040 构建、V5 救砖与主机测试 |
| [`configuration-zh_CN.md`](configuration-zh_CN.md) | Kconfig / `sdkconfig` 配置项说明 |
| [`architecture-zh_CN.md`](architecture-zh_CN.md) | 系统任务、数据流与模块架构 |
| [`user_guide-zh_CN.md`](user_guide-zh_CN.md) | 4.3 寸触摸屏界面与操作说明 |
| [`../datafiles/README-zh_CN.md`](../datafiles/README-zh_CN.md) | microSD 卡离线矢量地图（`.mbtiles`）与航空数据目录 |
| [`database_maintenance-zh_CN.md`](database_maintenance-zh_CN.md) | 机型库与航空识别数据库构建维护 |

## 通信接口与协议

| 文档 | 内容 |
|---|---|
| [`ble_protocol-zh_CN.md`](ble_protocol-zh_CN.md) | BLE GATT 服务与特征协议（GDL90、电台、仪表、飞行计划） |
| [`receiver-discovery.md`](receiver-discovery.md) | 局域网接收器自动发现（UDP 49190 PKD1/PKD2 + mDNS） |
| [`instrument-control-api.md`](instrument-control-api.md) | 仪表控制与遥测 API（QNH / IMU 调平，BLE + Wi-Fi HTTP） |
| [`airband-scan-api.md`](airband-scan-api.md) | 航空电台扫描 HTTP API |
| [`../firmware/PROTOCOL_P4_RP2040_UART.md`](../firmware/PROTOCOL_P4_RP2040_UART.md) | ESP32-P4 ↔ RP2040 UART 链路协议 |

## 硬件参考（各代板型）

| 文档 | 内容 |
|---|---|
| [`hardware/README-zh_CN.md`](hardware/README-zh_CN.md) | 主机载板硬件资料与引脚总览 |
| [`hardware/board_pinout-zh_CN.md`](hardware/board_pinout-zh_CN.md) | Waveshare ESP32-P4 4.3 寸载板引脚定义 |
| [`../hardware/expansion-board-v4/README.md`](../hardware/expansion-board-v4/README.md) | V4 扩展板（含 KiCad 设计源与制造包） |
| [`../hardware/expansion-board-v3/README.md`](../hardware/expansion-board-v3/README.md) | V3 扩展板（归档） |
| [`../hardware/expansion-board-v2/README.md`](../hardware/expansion-board-v2/README.md) | V2 扩展板（归档） |
| [`../hardware/expansion-board-v1/README.md`](../hardware/expansion-board-v1/README.md) | V1 载板（归档） |
