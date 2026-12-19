# firmware/rp2040 — RP2040 扩展板固件（adsb1090）

## 当前构建与版本边界

名为`v5`的当前frontend针对正式V5.3直控接法，不兼容V5.0/V5.2旧TCA/GRF/READY方案；当前源码没有单独V5.2固件目标，不支持历史profile或混刷兼容。

`build.sh`默认仍为legacy；`PK_RF_FRONTEND=v4_13`和`PK_RF_FRONTEND=v5`是明确的不同控制配置，RP镜像不能泛称为“与P4板型无关”。V5包含完整六路RF来源/增益、两口保护与INA监测，以及UART自刷/CC13代刷/服务，不只是启动安全暂态。V5输出在`build_v5/`，旧构建仍在`build/`。

本地V5例示：`PK_RF_FRONTEND=v5 PK_FW_BUILD_NUMBER=2 ./build.sh`。2仅是显式输入示例，不是永久编号；由实际构建/打包流程分配。缺省build0仅开发诊断，不可作为安装候选；真实版本/身份来自共享`fw_build_identity.h`，不按文件名或P4版本伪造RP版本。

V5日常更新走P4维护页的SD/UART流程，UF2用于ROM恢复；不套用旧板双USB/实体BOOTSEL日常流程。下方发布链和历史大小只对旧板既有产物成立。

1090 MHz 解调协处理器固件：PIO 沿捕获 + Mode-S 帧成形 + 与 P4 的 UART
链路。产物路径由明确的frontend配置决定，大小以实际构建为准；82432B是历史快照，不是当前镜像上限。适用流程见[`firmware_update.md`](../../docs/firmware_update.md)。

## 构建

```bash
./build.sh
```

无参数全量构建；产物落在 `build/adsb1090.uf2`，末尾打印 sha256。要求：

- cmake >= 3.16、宿主 C/C++ 编译器（编译 picotool、pioasm 等宿主工具）；
- `arm-none-eabi-gcc` 在 PATH，**必须含 newlib**（pico-sdk 硬编码
  `--specs=nosys.specs`）：
  - 本机（macOS）：`brew install --cask gcc-arm-embedded`
    （实测 15.3.Rel1；brew formula 版不含 newlib，必编不过）；
  - CI（ubuntu-latest）：`apt-get install gcc-arm-none-eabi
    libnewlib-arm-none-eabi libstdc++-arm-none-eabi-newlib`
    （runner 镜像自带 cmake/python3）。
    注意版本偏移：apt 装的是 13.x，本机构建用的是 15.3.Rel1——
    构建后核对 CI 日志（UF2 大小/sha256 与本地产物对拍）。
- 首次构建需联网（tarball 均带 URL_HASH 完整性校验，取回后缓存在
  `build/` 下）。

## 依赖 pin（全部钉死在 CMakeLists.txt，唯一事实源）

| 依赖 | pin | 原因 |
|---|---|---|
| pico-sdk | 2.1.1 release tarball + URL_HASH | 版本可复现 |
| tinyusb | commit `86ad6e56`（pico-sdk 2.1.1 官方 submodule pin）tarball + URL_HASH | SDK 的 **tarball 不含 submodule**，SDK 2.1.1 亦不会自取；必须显式取回并钉在官方 submodule SHA 上 |
| picotool | 2.1.1 release tarball + URL_HASH | SDK 找不到已装 picotool 时会从 git **develop 分支**自取（GIT_TAG 不可 pin）；提前自建同版本并注册同名目标，把 SDK 的自取短路掉 |

注意：

- 本工程**不读** `PICO_SDK_PATH`（build.sh 会主动 unset 残留值）；
- `set_target_properties(... SUFFIX ".elf")` 是 picotool 2.1.1 的兼容
  quirk：它按扩展名识别输入文件，无后缀的默认产物名会被拒。

## 发布链

`build.sh` 同时服务于本地与 CI
（`.github/workflows/release-esp32p4-firmware.yml`）：tag 发布时把
`build/adsb1090.uf2` 拷到 `dist/site/firmware/rp2040/latest/`（刷机页
"latest" 直链）与 `dist/release/pilot-kit-box-rp2040-<version>.uf2`
（Release 资产）。以上拷贝/发布仅限旧板；V5独立构建且不上传。旧链只在完整构建
（`BUILD_IS_COMPLETE == 'true'`）时产出。
