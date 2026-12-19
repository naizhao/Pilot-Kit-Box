# CC1312R 预构建镜像（随发布包分发）

## 为什么这里会有一个二进制

CC1312R 的镜像**无法在 CI 上构建**：它要 TI SimpleLink SDK（体积大、需接受
许可、不适合放进公共 CI），而本仓库的 workflow 里既没有 SDK 也没有 CC1312R
构建步骤。所以这个已构建产物直接提交进仓库，由发布流程原样带走。

## 当前镜像范围

本目录镜像用 TI SimpleLink SDK 8.33.00.16 构建，SHA-256：

    50904737ad46fb71d87f67ae75688e0f07852e9e19a215be4d0b7814f4c07307

它包含 RX-only 的 TI RF Driver/NoRTOS 命令链、32+4 bit 完整 UAT sync 校验、
30/48/552 B 可变帧、RF→CC SPI→RP→P4 v1.4 传输、IRQ 即时通知，以及终止
错误/连续 probe 失败后的 cancel→termination→close→reopen 恢复。每秒只读
`RF_getRssi()` 活性探针、idle/noise RSSI、原始错误和重初始化计数会沿协议进入
P4 诊断页。

未连接 978 MHz 天线时零空中帧不是硬件故障；真实灵敏度和空中 30/48/552 B 捕获
须接天线现场验收。

## 代刷通路

镜像通过 RP2040 的 ROM SSI 代理通道写入 CC1312R：目标身份读取、整片擦除、
写入、设备端 CRC32 校验与复位。升级入口是 CDC 命令 `U`，详见
`docs/firmware_update.md`。

## CCFG

    BL_CONFIG = 0xC5FF0DC5
    BOOTLOADER_ENABLE=0xC5  BL_ENABLE=0xC5  BL_PIN_NUMBER=13(DIO13)  BL_LEVEL=1(高有效)

这保证烧进去之后可以用 RP2040 经 ROM 串行 bootloader 升级（CDC `U`），
不必再动仿真器。详见 `docs/firmware_update.md`。

## 怎么更新这个文件

    export SIMPLELINK_SDK_ROOT=/path/to/simplelink_cc13xx_cc26xx_sdk_8_33_00_16
    export SDK_ARCHIVE=/path/to/simplelink_cc13xx_cc26xx_sdk_8_33_00_16_full.zip
    cd firmware/cc1312r && make
    cp build/adsb978_cc13.bin release/
    shasum -a 256 release/adsb978_cc13.bin > release/adsb978_cc13.bin.sha256

`make` 里挂着 `check_ccfg.py` 门禁，CCFG 不对构建就会失败，不会产出错的镜像。
