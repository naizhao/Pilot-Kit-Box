#!/usr/bin/env bash
# build.sh — Pilot-Kit ESP32-P4 唯一合法构建/烧录入口（默认目标：V5）。
#
# 核心规则（2026-12-02 事故根治与默认 V5 裁定）：
# 1. 默认永远构建/烧录 V5（build_v5 + sdkconfig.defaults.v5），除非传入显式 override 参数：
#      - 位置参数：./build.sh v4 build  /  ./build.sh v3 build  /  ./build.sh p4rev1 build
#      - 标志参数：./build.sh --board=v4 build  /  ./build.sh --board v4 flash
#      - 环境变量：PK_BOARD_OVERRIDE=v4 ./build.sh build
#      - 显式隔离目录：./build.sh -B build_v4 -DSDKCONFIG_DEFAULTS=... build
# 2. CMakeLists.txt 强制要求 PK_BUILD_WRAPPER=1、ESP_IDF_VERSION=6.0 与（非 V5 时的）
#    PK_ALLOW_NON_V5=1，彻底阻断绕过本脚本直接调用 `idf.py` 或误刷非 V5 固件。
# 3. 完整环境兜底：即使在空环境变量 shell（env -i HOME=$HOME PATH=/usr/bin:/bin）中运行，
#    也会自动探测 IDF_PATH、IDF_TOOLS_PATH、IDF_PYTHON_ENV_PATH、ESP_IDF_VERSION、
#    ESP_ROM_ELF_DIR、OPENOCD_SCRIPTS 及 cmake/ninja/riscv32 工具链 PATH。
# 4. 烧录防呆：自动发现 ESP32-P4（0x303A / 0x1A86）端口并严格拒绝 RP2040（0x2E8A）。
# 5. 内置 `./build.sh rescue-v5`：不拆机通过 J4 开机窗口捕获 ESP32-P4 并刷回 V5 固件。
#
# 常用命令（在仓库根目录或 firmware/ 目录均可运行）：
#   ./build.sh                  # 默认构建 V5（等价于 ./build.sh build）
#   ./build.sh build            # 默认构建 V5
#   ./build.sh flash            # 默认刷入 V5（自动识别 ESP32-P4 端口）
#   ./build.sh flash monitor    # 刷入 V5 并打开串口监视
#   ./build.sh -p <PORT> flash  # 指定端口刷入 V5
#   ./build.sh v4 build         # 显式 override 构建 V4
#   ./build.sh --board=v3 build # 显式 override 构建 V3
#   ./build.sh rescue-v5        # 不拆机 J4 救砖回 V5
#   ./build.sh env              # 打印自动解析后的环境配置

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

usage() {
    cat <<'EOF'
Pilot-Kit ESP32-P4 构建/烧录入口（默认目标：V5）

默认 V5 用法：
  ./build.sh                         默认构建 V5（build_v5）
  ./build.sh build                   默认构建 V5
  ./build.sh flash                   默认刷入 V5（自动检测 ESP32-P4 端口）
  ./build.sh -p <PORT> flash         指定端口刷入 V5
  ./build.sh flash monitor           刷入 V5 并打开串口日志
  ./build.sh rescue-v5 [timeout]     不拆机 J4 开机窗口救砖回 V5
  ./build.sh env                     查看当前自动兜底解析出的 ESP-IDF 环境

显式 Override 非 V5 板型（仅在确需维护旧硬件时使用）：
  ./build.sh v4 build
  ./build.sh --board=v4 -p <PORT> flash
  ./build.sh v3 build
  ./build.sh p4rev1 build
  PK_BOARD_OVERRIDE=v4 ./build.sh build
EOF
}

if [ "${1:-}" = "-h" ] || [ "${1:-}" = "--help" ]; then
    usage
    exit 0
fi

# --- 1. 基础 PATH 与核心构建护栏变量 ------------------------------------
export PK_BUILD_WRAPPER=1
case ":${PATH:-}:" in
    *:/usr/bin:*) ;;
    *) export PATH="${PATH:+${PATH}:}/usr/bin:/bin:/usr/sbin:/sbin" ;;
esac

prepend_path_dir() {
    local d="${1:-}"
    if [ -n "$d" ] && [ -d "$d" ]; then
        case ":${PATH}:" in
            *":${d}:"*) ;;
            *) export PATH="${d}:${PATH}" ;;
        esac
    fi
}

# --- 2. 完整 ESP-IDF 环境自动探测与兜底 ---------------------------------
# 2.1 IDF_TOOLS_PATH
if [ -z "${IDF_TOOLS_PATH:-}" ] || [ ! -d "${IDF_TOOLS_PATH}" ]; then
    for cand in "${HOME}/.espressif/tools" "${HOME}/.espressif"; do
        if [ -d "$cand" ]; then
            IDF_TOOLS_PATH="$cand"
            break
        fi
    done
fi
: "${IDF_TOOLS_PATH:=${HOME}/.espressif/tools}"
export IDF_TOOLS_PATH

# 2.2 IDF_PATH（优先保留已传入的有效值，否则自动扫描常见安装位置）
if [ -z "${IDF_PATH:-}" ] || [ ! -d "${IDF_PATH}" ]; then
    IDF_PATH=""
    for cand in \
        "${HOME}/.espressif/v6.0.1/esp-idf" \
        "${HOME}/esp/esp-idf"
    do
        if [ -f "${cand}/tools/idf.py" ]; then
            IDF_PATH="$cand"
            break
        fi
    done
    if [ -z "$IDF_PATH" ]; then
        cand="$(find "${HOME}/.espressif" -maxdepth 3 -name idf.py -path "*/tools/idf.py" 2>/dev/null | sort -r | head -1 || true)"
        if [ -n "$cand" ]; then
            IDF_PATH="$(dirname "$(dirname "$cand")")"
        fi
    fi
fi
if [ -z "${IDF_PATH:-}" ] || [ ! -f "${IDF_PATH}/tools/idf.py" ]; then
    echo "❌ build.sh: 未找到可用的 ESP-IDF（已检查 IDF_PATH 与 ~/.espressif/）。请安装 ESP-IDF v6.0.x 或显式传入 IDF_PATH。" >&2
    exit 1
fi
export IDF_PATH

# 2.3 ESP_IDF_VERSION（未传入时从 version.cmake 提取 major.minor，最终兜底 6.0）
if [ -z "${ESP_IDF_VERSION:-}" ]; then
    VER_CMAKE="${IDF_PATH}/tools/cmake/version.cmake"
    if [ -f "$VER_CMAKE" ]; then
        VER_MAJ="$(sed -n 's/^[[:space:]]*set(IDF_VERSION_MAJOR[[:space:]]*\([0-9][0-9]*\)).*/\1/p' "$VER_CMAKE" | head -1)"
        VER_MIN="$(sed -n 's/^[[:space:]]*set(IDF_VERSION_MINOR[[:space:]]*\([0-9][0-9]*\)).*/\1/p' "$VER_CMAKE" | head -1)"
        if [ -n "$VER_MAJ" ] && [ -n "$VER_MIN" ]; then
            ESP_IDF_VERSION="${VER_MAJ}.${VER_MIN}"
        fi
    fi
fi
: "${ESP_IDF_VERSION:=6.0}"
export ESP_IDF_VERSION

# 2.4 IDF_PYTHON_ENV_PATH（自动探测 venv 并保持旧符号链接兼容）
if [ -z "${IDF_PYTHON_ENV_PATH:-}" ] || [ ! -x "${IDF_PYTHON_ENV_PATH}/bin/python" ]; then
    IDF_PYTHON_ENV_PATH=""
    for cand in \
        "${IDF_TOOLS_PATH}/python/v6.0.1/venv" \
        "${IDF_TOOLS_PATH}/python_env/idf6.0_py3.13_env" \
        "${HOME}/.espressif/python_env/idf6.0_py3.13_env"
    do
        if [ -x "${cand}/bin/python" ]; then
            IDF_PYTHON_ENV_PATH="$cand"
            break
        fi
    done
    if [ -z "$IDF_PYTHON_ENV_PATH" ]; then
        cand="$(find "${IDF_TOOLS_PATH}/python" "${IDF_TOOLS_PATH}/python_env" "${HOME}/.espressif/python_env" \
            -maxdepth 3 -path "*/bin/python" 2>/dev/null | sort -r | head -1 || true)"
        if [ -n "$cand" ]; then
            IDF_PYTHON_ENV_PATH="$(dirname "$(dirname "$cand")")"
        fi
    fi
fi
if [ -z "${IDF_PYTHON_ENV_PATH:-}" ] || [ ! -x "${IDF_PYTHON_ENV_PATH}/bin/python" ]; then
    echo "❌ build.sh: 未找到 ESP-IDF Python 虚拟环境（IDF_PYTHON_ENV_PATH）。" >&2
    exit 1
fi
export IDF_PYTHON_ENV_PATH

EXPECTED_VENV="${IDF_TOOLS_PATH}/python_env/idf6.0_py3.13_env"
if [ -d "${IDF_PYTHON_ENV_PATH}" ] && [ ! -e "$EXPECTED_VENV" ]; then
    mkdir -p "${IDF_TOOLS_PATH}/python_env" 2>/dev/null || true
    ln -sfn "${IDF_PYTHON_ENV_PATH}" "$EXPECTED_VENV" 2>/dev/null || true
fi
HOME_EXPECTED_VENV="${HOME}/.espressif/python_env/idf6.0_py3.13_env"
if [ -d "${IDF_PYTHON_ENV_PATH}" ] && [ ! -e "$HOME_EXPECTED_VENV" ]; then
    mkdir -p "${HOME}/.espressif/python_env" 2>/dev/null || true
    ln -sfn "${IDF_PYTHON_ENV_PATH}" "$HOME_EXPECTED_VENV" 2>/dev/null || true
fi

# 2.5 ESP_ROM_ELF_DIR（避免 gen_gdbinit.py 在精简环境下报 OSError）
if [ -z "${ESP_ROM_ELF_DIR:-}" ] || [ ! -d "${ESP_ROM_ELF_DIR}" ]; then
    if [ -d "${IDF_TOOLS_PATH}/esp-rom-elfs" ]; then
        cand="$(find "${IDF_TOOLS_PATH}/esp-rom-elfs" -mindepth 1 -maxdepth 1 -type d 2>/dev/null | sort -r | head -1 || true)"
        if [ -n "$cand" ]; then
            ESP_ROM_ELF_DIR="$cand"
        fi
    fi
fi
if [ -n "${ESP_ROM_ELF_DIR:-}" ]; then
    export ESP_ROM_ELF_DIR
fi

# 2.6 OPENOCD_SCRIPTS 与组件本地存储兜底
if [ -z "${OPENOCD_SCRIPTS:-}" ] || [ ! -d "${OPENOCD_SCRIPTS}" ]; then
    if [ -d "${IDF_TOOLS_PATH}/openocd-esp32" ]; then
        cand="$(find "${IDF_TOOLS_PATH}/openocd-esp32" -maxdepth 5 -type d -path "*/share/openocd/scripts" 2>/dev/null | sort -r | head -1 || true)"
        if [ -n "$cand" ]; then
            OPENOCD_SCRIPTS="$cand"
            export OPENOCD_SCRIPTS
        fi
    fi
fi
if [ -z "${IDF_COMPONENT_LOCAL_STORAGE_URL:-}" ] && [ -d "${IDF_TOOLS_PATH}/components" ]; then
    export IDF_COMPONENT_LOCAL_STORAGE_URL="file://${IDF_TOOLS_PATH}"
fi

# 2.7 工具链二进制目录补齐到 PATH（纯兜底，零预设环境也能编）
CMAKE_BIN="$(find "${IDF_TOOLS_PATH}/cmake" -maxdepth 5 -name cmake -type f 2>/dev/null | sort -r | head -1 || true)"
NINJA_BIN="$(find "${IDF_TOOLS_PATH}/ninja" -maxdepth 3 -name ninja -type f 2>/dev/null | sort -r | head -1 || true)"
RV_GCC="$(find "${IDF_TOOLS_PATH}/riscv32-esp-elf" -maxdepth 5 -name riscv32-esp-elf-gcc -type f 2>/dev/null | sort -r | head -1 || true)"
RV_GDB="$(find "${IDF_TOOLS_PATH}/riscv32-esp-elf-gdb" -maxdepth 5 -name riscv32-esp-elf-gdb -type f 2>/dev/null | sort -r | head -1 || true)"
ULP_GCC="$(find "${IDF_TOOLS_PATH}/esp32ulp-elf" -maxdepth 5 -name esp32ulp-elf-as -type f 2>/dev/null | sort -r | head -1 || true)"
CLANG_BIN="$(find "${IDF_TOOLS_PATH}/esp-clang" -maxdepth 5 -name clang -type f 2>/dev/null | sort -r | head -1 || true)"
OPENOCD_BIN="$(find "${IDF_TOOLS_PATH}/openocd-esp32" -maxdepth 5 -name openocd -type f 2>/dev/null | sort -r | head -1 || true)"

prepend_path_dir "${IDF_PATH}/tools"
[ -n "$OPENOCD_BIN" ] && prepend_path_dir "$(dirname "$OPENOCD_BIN")"
[ -n "$CLANG_BIN" ]   && prepend_path_dir "$(dirname "$CLANG_BIN")"
[ -n "$ULP_GCC" ]     && prepend_path_dir "$(dirname "$ULP_GCC")"
[ -n "$RV_GDB" ]      && prepend_path_dir "$(dirname "$RV_GDB")"
[ -n "$RV_GCC" ]      && prepend_path_dir "$(dirname "$RV_GCC")"
[ -n "$NINJA_BIN" ]   && prepend_path_dir "$(dirname "$NINJA_BIN")"
[ -n "$CMAKE_BIN" ]   && prepend_path_dir "$(dirname "$CMAKE_BIN")"
prepend_path_dir "${IDF_PYTHON_ENV_PATH}/bin"

if [ "${1:-}" = "env" ]; then
    echo "PK_BUILD_WRAPPER=${PK_BUILD_WRAPPER}"
    echo "IDF_PATH=${IDF_PATH}"
    echo "IDF_TOOLS_PATH=${IDF_TOOLS_PATH}"
    echo "IDF_PYTHON_ENV_PATH=${IDF_PYTHON_ENV_PATH}"
    echo "ESP_IDF_VERSION=${ESP_IDF_VERSION}"
    echo "ESP_ROM_ELF_DIR=${ESP_ROM_ELF_DIR:-}"
    echo "OPENOCD_SCRIPTS=${OPENOCD_SCRIPTS:-}"
    echo "CMAKE_BIN=${CMAKE_BIN:-$(command -v cmake || true)}"
    echo "NINJA_BIN=${NINJA_BIN:-$(command -v ninja || true)}"
    echo "RV_GCC=${RV_GCC:-$(command -v riscv32-esp-elf-gcc || true)}"
    exit 0
fi

# --- 3. 不拆机 J4 救砖模式（rescue-v5）----------------------------------
if [ "${1:-}" = "rescue-v5" ]; then
    shift || true
    TIMEOUT_SEC="${1:-90}"
    V5_DIR="${SCRIPT_DIR}/build_v5"
    for req in bootloader/bootloader.bin partition_table/partition-table.bin ota_data_initial.bin pilot_kit_box.bin; do
        if [ ! -f "${V5_DIR}/${req}" ]; then
            echo "❌ 缺少 ${V5_DIR}/${req}，请先运行: ./build.sh build" >&2
            exit 1
        fi
    done

    exec python - "$V5_DIR" "$TIMEOUT_SEC" <<'PYEOF'
import os, subprocess, sys, time
import serial.tools.list_ports as lp

v5_dir = sys.argv[1]
timeout_sec = float(sys.argv[2])

def find_espressif_port():
    # 通过 pyserial IOKit 精确匹配 Espressif (0x303A) 或 CH343 (0x1A86)，
    # 绝不误命中 RP2040 (0x2E8A)！
    for p in lp.comports():
        if not os.path.exists(p.device):
            continue
        if p.vid == 0x303A:
            return p.device, f"Espressif ({p.product or 'USB JTAG/Serial'})"
        if p.vid == 0x1A86:
            return p.device, f"CH343 UART ({p.product or 'H1'})"
    return None

print(f"🛟 [rescue-v5] 开始高频监听 ESP32-P4（等待 {int(timeout_sec)} 秒）...")
print("   请将盒子断电/关机（或先拔掉 J4），再开机并在出现启动画面瞬间插上 J4（或直接重启并迅速重插 J4）！")
print("   （开机前 3~5 秒内 GPIO 47 为高阻，R126 自动把 J4 切回 ESP32-P4，脚本会在 50ms 内抢先锁入 ROM 下载模式并刷入 V5）")
sys.stdout.flush()

deadline = time.time() + timeout_sec
last_tick = 0.0
found = None
while time.time() < deadline:
    found = find_espressif_port()
    if found:
        break
    now = time.time()
    if now - last_tick >= 5.0:
        rem = max(0, int(deadline - now))
        print(f"   ...仍在等待 ESP32-P4 枚举（剩余 {rem}s）")
        sys.stdout.flush()
        last_tick = now
    time.sleep(0.05)

if not found:
    print("❌ 超时未检测到 ESP32-P4（0x303A / CH343）端口。")
    sys.exit(2)

port, kind = found
print(f"🎯 捕获到 ESP32-P4 端口: {port} ({kind})！立即拉起 esptool 烧录 V5 固件...")
sys.stdout.flush()

cmd = [
    sys.executable, "-m", "esptool",
    "--chip", "esp32p4",
    "-p", port,
    "-b", "460800",
    "--before=default-reset",
    "--after=hard-reset",
    "write-flash",
    "--flash-mode", "dio",
    "--flash-freq", "80m",
    "--flash-size", "32MB",
    "0x2000", os.path.join(v5_dir, "bootloader/bootloader.bin"),
    "0x8000", os.path.join(v5_dir, "partition_table/partition-table.bin"),
    "0x10000", os.path.join(v5_dir, "ota_data_initial.bin"),
    "0x20000", os.path.join(v5_dir, "pilot_kit_box.bin"),
]
rc = subprocess.call(cmd)
if rc != 0:
    print(f"❌ esptool 返回 {rc}，如已错过开机窗口请重跑 ./build.sh rescue-v5 再试一次。")
    sys.exit(rc)
print("✅ V5 固件已成功烧回并硬重启！")
PYEOF
fi

# --- 4. 解析板型：默认 V5，仅在明确 override 参数时切到其他板型 ----------
validate_profile() {
    case "$1" in
        v5|v4|v3|p4rev1) return 0 ;;
        *)
            echo "❌ 非法板型参数: '$1'（仅支持 v5 / v4 / v3 / p4rev1）" >&2
            exit 1
            ;;
    esac
}

BOARD_PROFILE=""
BOARD_SOURCE=""
RAW_PASSTHROUGH=0
PASS_ARGS=()

# 4.1 环境变量 override（可被命令行显式参数覆盖）
if [ -n "${PK_BOARD_OVERRIDE:-}" ]; then
    validate_profile "${PK_BOARD_OVERRIDE}"
    BOARD_PROFILE="${PK_BOARD_OVERRIDE}"
    BOARD_SOURCE="override via PK_BOARD_OVERRIDE"
fi

# 4.2 位置首参 override（./build.sh v4 build / ./build.sh v3 ... / ./build.sh v5 ... / ./build.sh p4rev1 ...）
if [ "$#" -gt 0 ]; then
    case "$1" in
        v5|v4|v3|p4rev1)
            BOARD_PROFILE="$1"
            BOARD_SOURCE="override via positional arg"
            shift
            ;;
    esac
fi

# 4.3 扫描剩余参数中的 --board / --override-board / 显式 -B build_<profile>
while [ "$#" -gt 0 ]; do
    case "$1" in
        --board=*|--override-board=*)
            val="${1#*=}"
            validate_profile "$val"
            BOARD_PROFILE="$val"
            BOARD_SOURCE="override via ${1%%=*}"
            shift
            ;;
        --board|--override-board)
            if [ "$#" -lt 2 ]; then
                echo "❌ $1 缺少板型值（v5 / v4 / v3 / p4rev1）" >&2
                exit 1
            fi
            validate_profile "$2"
            BOARD_PROFILE="$2"
            BOARD_SOURCE="override via $1"
            shift 2
            ;;
        -B)
            if [ "$#" -lt 2 ]; then
                echo "❌ -B 缺少构建目录参数" >&2
                exit 1
            fi
            case "$2" in
                build_v5|*/build_v5)   dir_profile="v5" ;;
                build_v4|*/build_v4)   dir_profile="v4" ;;
                build_v3|*/build_v3)   dir_profile="v3" ;;
                build_p4rev1|*/build_p4rev1) dir_profile="p4rev1" ;;
                *)
                    echo "❌ 拒绝使用非隔离构建目录 '-B $2'！请使用默认 V5（build_v5）或显式指定 v4/v3/p4rev1。" >&2
                    exit 1
                    ;;
            esac
            if [ -n "$BOARD_PROFILE" ] && [ "$BOARD_PROFILE" != "$dir_profile" ]; then
                echo "❌ 参数冲突：板型为 '${BOARD_PROFILE}'，但构建目录为 '-B $2'（对应 '${dir_profile}'）。" >&2
                exit 1
            fi
            BOARD_PROFILE="$dir_profile"
            BOARD_SOURCE="${BOARD_SOURCE:-override via -B $2}"
            RAW_PASSTHROUGH=1
            PASS_ARGS+=("$1" "$2")
            shift 2
            ;;
        *)
            PASS_ARGS+=("$1")
            shift
            ;;
    esac
done

# 4.4 未指定任何 override 时，默认强制落到 V5
if [ -z "$BOARD_PROFILE" ]; then
    BOARD_PROFILE="v5"
    BOARD_SOURCE="default"
fi

# 非 V5（v4 / v3）仅在明确 override 时放行给 CMake 门禁；v5 与 p4rev1 默认均须为 V5 板型
if [ "$BOARD_PROFILE" = "v4" ] || [ "$BOARD_PROFILE" = "v3" ]; then
    export PK_ALLOW_NON_V5=1
else
    export PK_ALLOW_NON_V5=0
fi

# 无子命令参数时默认执行 build
if [ "${#PASS_ARGS[@]}" -eq 0 ]; then
    PASS_ARGS=("build")
fi

# 组装最终 idf.py 参数
ARGS=()
BUILD_DIR="build_${BOARD_PROFILE}"
if [ "$RAW_PASSTHROUGH" -eq 1 ]; then
    HAS_SDKCONFIG_DEFAULTS=0
    HAS_SDKCONFIG=0
    for a in "${PASS_ARGS[@]}"; do
        case "$a" in
            -DSDKCONFIG_DEFAULTS=*) HAS_SDKCONFIG_DEFAULTS=1 ;;
            -DSDKCONFIG=*)          HAS_SDKCONFIG=1 ;;
        esac
    done
    if [ "$HAS_SDKCONFIG_DEFAULTS" -eq 0 ]; then
        ARGS+=("-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.${BOARD_PROFILE}")
    fi
    if [ "$HAS_SDKCONFIG" -eq 0 ]; then
        ARGS+=("-DSDKCONFIG=${BUILD_DIR}/sdkconfig")
    fi
    ARGS+=("${PASS_ARGS[@]}")
else
    ARGS=(
        -B "$BUILD_DIR"
        "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.${BOARD_PROFILE}"
        "-DSDKCONFIG=${BUILD_DIR}/sdkconfig"
        "${PASS_ARGS[@]}"
    )
fi

echo "[build.sh] board=${BOARD_PROFILE} (${BOARD_SOURCE}) | IDF_PATH=${IDF_PATH} | ESP_IDF_VERSION=${ESP_IDF_VERSION} | ESP_ROM_ELF_DIR=${ESP_ROM_ELF_DIR:-<unset>}"

# --- 5. 烧录/监视端口真身防呆校验 + 自动发现 ESP32-P4 端口 --------------
WANT_PORT_OP=0
TARGET_PORT=""
prev=""
for a in "${ARGS[@]}"; do
    case "$a" in
        flash|app-flash|encrypted-flash|bootloader-flash|partition-table-flash|monitor)
            WANT_PORT_OP=1
            ;;
    esac
    if [ "$prev" = "-p" ] || [ "$prev" = "--port" ]; then
        TARGET_PORT="$a"
    else
        case "$a" in
            --port=*) TARGET_PORT="${a#*=}" ;;
            -p?*)     TARGET_PORT="${a#-p}" ;;
        esac
    fi
    prev="$a"
done

if [ -z "$TARGET_PORT" ] && [ -n "${ESPPORT:-}" ]; then
    TARGET_PORT="${ESPPORT}"
fi

if [ "$WANT_PORT_OP" -eq 1 ]; then
    if [ -n "$TARGET_PORT" ]; then
        if ! python - "$TARGET_PORT" <<'PYEOF'
import sys
import serial.tools.list_ports as lp

port = sys.argv[1]
for p in lp.comports():
    if p.device == port:
        if p.vid == 0x2E8A:
            sys.exit(1)
        break
sys.exit(0)
PYEOF
        then
            echo "❌ 拒绝操作：端口 ${TARGET_PORT} 当前枚举的是 RP2040（Raspberry Pi Pico / 0x2E8A），不是 ESP32-P4！" >&2
            echo "   若为 V5 板 J4 被切到 RP2040，请运行：./build.sh rescue-v5" >&2
            exit 1
        fi
    else
        # 未显式传 -p 时自动选择唯一的 ESP32-P4 端口（严格忽略 RP2040）
        AUTO_PORT="$(python - <<'PYEOF'
import os, sys
import serial.tools.list_ports as lp

p4_ports = []
rp_ports = []
for p in lp.comports():
    if not os.path.exists(p.device):
        continue
    if p.vid == 0x303A:
        p4_ports.append((p.device, f"Espressif ({p.product or 'USB JTAG/Serial'})"))
    elif p.vid == 0x1A86:
        p4_ports.append((p.device, f"CH343 UART ({p.product or 'H1'})"))
    elif p.vid == 0x2E8A:
        rp_ports.append(p.device)

if len(p4_ports) == 1:
    print(f"{p4_ports[0][0]}|{p4_ports[0][1]}")
    sys.exit(0)
if len(p4_ports) == 0:
    if rp_ports:
        print(f"ONLY_RP2040|{','.join(rp_ports)}", file=sys.stderr)
        sys.exit(2)
    print("NO_PORT|", file=sys.stderr)
    sys.exit(3)

desc = ", ".join(f"{dev} ({kind})" for dev, kind in p4_ports)
print(f"MULTI_PORT|{desc}", file=sys.stderr)
sys.exit(4)
PYEOF
        )" && AUTO_RC=0 || AUTO_RC=$?

        if [ "$AUTO_RC" -eq 0 ] && [ -n "$AUTO_PORT" ]; then
            SEL_DEV="${AUTO_PORT%%|*}"
            SEL_DESC="${AUTO_PORT#*|}"
            echo "[build.sh] 自动选择 ESP32-P4 端口: ${SEL_DEV} (${SEL_DESC})"
            ARGS=(-p "$SEL_DEV" "${ARGS[@]}")
        elif [ "$AUTO_RC" -eq 2 ]; then
            echo "❌ 当前仅检测到 RP2040（0x2E8A），未检测到 ESP32-P4！拒绝烧录。" >&2
            echo "   若为 V5 板 J4 被切到 RP2040，请运行：./build.sh rescue-v5" >&2
            exit 1
        elif [ "$AUTO_RC" -eq 4 ]; then
            echo "❌ 检测到多个 ESP32-P4 串口，请用 -p <PORT> 显式指定目标设备。" >&2
            exit 1
        else
            echo "❌ 未检测到 ESP32-P4（0x303A / CH343）串口，请检查 USB 连接或使用 -p <PORT> 指定。" >&2
            exit 1
        fi
    fi
fi

exec python "${IDF_PATH}/tools/idf.py" "${ARGS[@]}"
