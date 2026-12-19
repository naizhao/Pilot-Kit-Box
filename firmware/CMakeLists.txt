# Top-level CMake file for the Pilot Kit Box firmware.
# Target: ESP32-P4 (set in sdkconfig.defaults via CONFIG_IDF_TARGET).
cmake_minimum_required(VERSION 3.16)

# 硬性构建门禁：彻底禁止绕过 ./build.sh 直接调用 idf.py / cmake。
# 历史事故（2026-12-02）：裸跑 idf.py 会丢失 ESP_IDF_VERSION=6.0（导致 ESP-Hosted
# 静默退化到 H2 SPI、Wi-Fi/BLE 全挂），并可能把非 V5 固件写入 V5 板（拉高 GPIO 47
# 将 V5.3 的 J4 USB-MUX 切至 RP2040 且 GPS 引脚错配）。
if(NOT "$ENV{PK_BUILD_WRAPPER}" STREQUAL "1")
    message(FATAL_ERROR
        "\n====================================================================\n"
        "禁止直接调用 idf.py 或 cmake！\n"
        "请改用包装脚本 ./build.sh（默认构建/烧录 V5）：\n"
        "  默认 V5：./build.sh build  /  ./build.sh flash\n"
        "  显式覆盖旧板：./build.sh v4 build  或  ./build.sh --board=v4 build\n"
        "  J4 救砖：./build.sh rescue-v5\n"
        "====================================================================")
endif()

# 环境兜底：若调用方未显式传入 ESP_IDF_VERSION，自动从 IDF version.cmake 读取并兜底为 6.0，
# 防止 esp_wifi_remote / esp_hosted Kconfig 条件评估失败导致静默退化。
if("$ENV{ESP_IDF_VERSION}" STREQUAL "")
    set(_pk_idf_ver "")
    if(DEFINED ENV{IDF_PATH} AND EXISTS "$ENV{IDF_PATH}/tools/cmake/version.cmake")
        file(READ "$ENV{IDF_PATH}/tools/cmake/version.cmake" _pk_ver_cmake)
        string(REGEX MATCH "set\\(IDF_VERSION_MAJOR[ \t]+([0-9]+)\\)" _pk_m_maj "${_pk_ver_cmake}")
        set(_pk_ver_maj "${CMAKE_MATCH_1}")
        string(REGEX MATCH "set\\(IDF_VERSION_MINOR[ \t]+([0-9]+)\\)" _pk_m_min "${_pk_ver_cmake}")
        set(_pk_ver_min "${CMAKE_MATCH_1}")
        if(NOT _pk_ver_maj STREQUAL "" AND NOT _pk_ver_min STREQUAL "")
            set(_pk_idf_ver "${_pk_ver_maj}.${_pk_ver_min}")
        endif()
    endif()
    if(_pk_idf_ver STREQUAL "")
        set(_pk_idf_ver "6.0")
    endif()
    set(ENV{ESP_IDF_VERSION} "${_pk_idf_ver}")
    message(STATUS "Pilot Kit Box: ESP_IDF_VERSION 未传入，已自动兜底为 $ENV{ESP_IDF_VERSION}")
endif()

if(NOT "$ENV{ESP_IDF_VERSION}" STREQUAL "6.0")
    message(FATAL_ERROR
        "ESP_IDF_VERSION 必须为 6.0（当前值='$ENV{ESP_IDF_VERSION}'）。"
        "拒绝构建以防 ESP-Hosted 静默退化至 ESP32-H2 SPI 导致 Wi-Fi/BLE 失效。")
endif()

# 兜底 ESP_ROM_ELF_DIR，避免 gen_gdbinit.py 在精简环境下报 OSError。
if("$ENV{ESP_ROM_ELF_DIR}" STREQUAL "")
    set(_pk_tools_root "$ENV{IDF_TOOLS_PATH}")
    if(_pk_tools_root STREQUAL "" AND DEFINED ENV{HOME})
        set(_pk_tools_root "$ENV{HOME}/.espressif/tools")
    endif()
    if(EXISTS "${_pk_tools_root}/esp-rom-elfs")
        file(GLOB _pk_rom_dirs LIST_DIRECTORIES true "${_pk_tools_root}/esp-rom-elfs/*")
        list(SORT _pk_rom_dirs ORDER DESCENDING)
        foreach(_pk_d IN LISTS _pk_rom_dirs)
            if(IS_DIRECTORY "${_pk_d}")
                set(ENV{ESP_ROM_ELF_DIR} "${_pk_d}")
                message(STATUS "Pilot Kit Box: ESP_ROM_ELF_DIR 未传入，已自动兜底为 $ENV{ESP_ROM_ELF_DIR}")
                break()
            endif()
        endforeach()
    endif()
endif()

# Pull components from the in-tree `components/` directory. The Mode-S
# decoder lives at main/mode_s.{c,h} (BSD-3 notice in-file).
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/components")


# Local version = version.txt + current git short hash, e.g. "v0.8.0-ce49d37".
# An explicit -DPROJECT_VER (used by release CI) wins and stays exactly equal
# to the release tag so firmware metadata and asset names remain aligned.
if(NOT DEFINED PROJECT_VER OR PROJECT_VER STREQUAL "")
    file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/version.txt" PK_BASE_VER LIMIT_COUNT 1)
    execute_process(COMMAND git rev-parse --short HEAD
                    WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
                    OUTPUT_VARIABLE PK_GIT_SHA OUTPUT_STRIP_TRAILING_WHITESPACE
                    ERROR_QUIET)
    if(PK_GIT_SHA)
        set(PROJECT_VER "${PK_BASE_VER}-${PK_GIT_SHA}")
    else()
        set(PROJECT_VER "${PK_BASE_VER}")
    endif()
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(pilot_kit_box)

if(NOT CONFIG_ESP_HOSTED_CP_TARGET_ESP32C6 OR NOT CONFIG_ESP_HOSTED_SDIO_HOST_INTERFACE)
    message(FATAL_ERROR
        "ESP-Hosted 必须使用 ESP32-C6 SDIO（CONFIG_ESP_HOSTED_CP_TARGET_ESP32C6=y 且 "
        "CONFIG_ESP_HOSTED_SDIO_HOST_INTERFACE=y），拒绝构建错误网络配置！")
endif()

# 默认 V5 门禁：除非调用方通过 ./build.sh 显式传入 override（PK_ALLOW_NON_V5=1），
# 否则一律拒绝构建非 V5 固件，杜绝因陈旧 sdkconfig 或误操作刷错板型。
if(NOT CONFIG_PK_BOARD_PROFILE_V5 AND NOT "$ENV{PK_ALLOW_NON_V5}" STREQUAL "1")
    message(FATAL_ERROR
        "\n====================================================================\n"
        "当前配置不是 V5 板型，且未传入显式 override（PK_ALLOW_NON_V5!=1）！\n"
        "本仓库默认仅构建/烧录 V5 固件。\n"
        "若确需构建旧板型，请显式指定覆盖参数：\n"
        "  ./build.sh v4 build\n"
        "  ./build.sh --board=v4 -p <PORT> flash\n"
        "  PK_BOARD_OVERRIDE=v4 ./build.sh build\n"
        "====================================================================")
endif()

if(CONFIG_PK_BOARD_PROFILE_V5)
    idf_build_get_property(PK_EFFECTIVE_VERSION PROJECT_VER)
    if(NOT PK_EFFECTIVE_VERSION MATCHES "^v?5\\.[0-9]+\\.[0-9]+([+-].*)?$")
        message(FATAL_ERROR "V5 requires a v5 firmware identity; seed CONFIG_APP_PROJECT_VER in its isolated sdkconfig")
    endif()
    if(NOT CONFIG_PARTITION_TABLE_CUSTOM_FILENAME STREQUAL "partitions.v5.csv")
        message(FATAL_ERROR "V5 requires partitions.v5.csv; do not use the legacy factory partition table")
    endif()
endif()

# Confirm DMA framebuffer adoption independently of rev3 bridge VSYNC.
# The patched DPI translation unit is generated inside this build directory.
if(CONFIG_PK_BOARD_PROFILE_V5)
    string(REGEX REPLACE "^v" "" PK_FW_APP_SEMVER "${PK_EFFECTIVE_VERSION}")
    if(NOT PK_FW_APP_SEMVER MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)$")
        message(FATAL_ERROR "V5 update identity requires an exact three-part app version")
    endif()
    set(PK_FW_BUILD_MAJOR "${CMAKE_MATCH_1}")
    set(PK_FW_BUILD_MINOR "${CMAKE_MATCH_2}")
    set(PK_FW_BUILD_PATCH "${CMAKE_MATCH_3}")
    foreach(field PK_FW_BUILD_MAJOR PK_FW_BUILD_MINOR PK_FW_BUILD_PATCH)
        if(${field} GREATER 65535 OR "${${field}}" MATCHES "^0[0-9]")
            message(FATAL_ERROR "V5 app version field is not canonical uint16")
        endif()
    endforeach()
    set(PK_FW_BUILD_NUMBER "${CONFIG_PK_FW_BUILD_NUMBER}")
    configure_file(cmake/pk_fw_build_config.h.in config/pk_fw_build_config.h @ONLY)
endif()

include("${CMAKE_CURRENT_LIST_DIR}/cmake/display_dma_sync.cmake")
pk_enable_display_dma_sync()

# Preserve SDMMC transaction errors and isolate failed microSD data access.
include("${CMAKE_CURRENT_LIST_DIR}/cmake/sd_transaction_safety.cmake")
pk_enable_sd_transaction_safety()

# 构建期护栏：调度器启动前那段内部堆窗口只有 ~65KB，余量已不足 2KB，再往
# 内部 .bss 加静态数据就会开机 boot loop（机理见脚本头注释，2026-08-01 实测）。
idf_build_get_property(python PYTHON)
add_custom_command(TARGET ${CMAKE_PROJECT_NAME}.elf POST_BUILD
    COMMAND ${python} "${CMAKE_CURRENT_LIST_DIR}/scripts/check_early_heap.py"
            "$<TARGET_FILE:${CMAKE_PROJECT_NAME}.elf>"
    VERBATIM)
