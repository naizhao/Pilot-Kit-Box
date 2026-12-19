# CC1312R 978 MHz RX-only 固件构建
#
# 跑法：
#   export SIMPLELINK_SDK_ROOT=~/ti/simplelink_cc13xx_cc26xx_sdk_8_33_00_16
#   cd firmware/cc1312r && make
BUILD_DIR ?= build
PK_FW_BUILD_NUMBER ?= 0
SDK   ?= $(SIMPLELINK_SDK_ROOT)
# 与 SIMPLELINK_SDK_ROOT 同版本的官方 SDK 完整压缩包，构建前必须设置。
SDK_ARCHIVE ?=
CROSS ?= arm-none-eabi-
CC    := $(CROSS)gcc
OBJCOPY := $(CROSS)objcopy

DEV   := cc13x2_cc26x2
DEVP  := $(SDK)/source/ti/devices/$(DEV)
OVERLAY ?= $(BUILD_DIR)/ti-sdk
OVERLAY_MARKER := $(OVERLAY)/.prepared-8.33.00.16
DRIVERS := $(OVERLAY)/source/ti/drivers
NORTOS := $(SDK)/kernel/nortos
LINKER := $(OVERLAY)/examples/nortos/CC1312R1_LAUNCHXL/prop_rf/rfPacketRx/gcc/cc13x2_cc26x2_nortos.lds

CFLAGS := -std=c11 -mcpu=cortex-m4 -mthumb -mfloat-abi=hard -mfpu=fpv4-sp-d16 \
          -O2 -g3 -Wall -Wextra -Werror -ffunction-sections -fdata-sections \
          -fstack-usage \
          -DDeviceFamily_CC13X2 \
          -DPK_FW_BUILD_NUMBER=$(PK_FW_BUILD_NUMBER) \
          -I. -I../components/rp_cc13xx_codec -I../components/adsb_link_codec \
          -I$(OVERLAY)/source -I$(SDK)/source -I$(NORTOS) -I$(NORTOS)/posix \
          -I$(DEVP)/inc

LDFLAGS := -mcpu=cortex-m4 -mthumb -mfloat-abi=hard -mfpu=fpv4-sp-d16 \
           -Wl,-T,$(LINKER) -Wl,-Map,$(BUILD_DIR)/adsb978_cc13.map \
           -Wl,-eresetISR -nostartfiles -static \
           --specs=nano.specs --specs=nosys.specs -Wl,--gc-sections

# ccfg.c 用**本目录**这一份，不是 SDK 那份：SDK 自带的默认 BOOTLOADER_ENABLE=0x00
# （禁用 ROM bootloader），照默认烧进去之后这颗片子就只能靠 cJTAG 仿真器更新，
# RP2040 的 SSI0 代刷通道会彻底失效。本地这份把 bootloader + backdoor 打开。
# 它内部再 #include SDK 的 ccfg.c，所以 SDK 那份不能再单独列进来（会重复定义）。
#
# ⚠ 注意 OBJS 用了 $(notdir)：同名 .c 到底编哪一个由 VPATH 顺序决定，而 `.`
# 排在最前——也就是说**光把 SDK 那行从 SRCS_C 删掉并不能切换**，反过来光加也
# 没用。真要切换得动文件本身。这个隐式行为已被 check_ccfg.py 的构建门禁兜住。
SRCS_C := main.c spi_slave.c uat_phy.c uat_rf.c uat_radio_config.c \
          ti_platform.c ccfg.c \
          ../components/rp_cc13xx_codec/rp_cc13xx_codec.c \
          ../components/adsb_link_codec/adsb_link_codec.c \
          $(NORTOS)/startup/startup_cc13x2_cc26x2_gcc.c
OBJS := $(patsubst %.c,$(BUILD_DIR)/%.o,$(notdir $(SRCS_C)))
VPATH := . ../components/rp_cc13xx_codec ../components/adsb_link_codec \
         $(NORTOS)/startup

RF_LIB := $(DRIVERS)/rf/lib/gcc/m4f/rf_multiMode_cc13x2.a
DRIVER_LIB := $(DRIVERS)/lib/gcc/m4f/drivers_cc13x2.a
NORTOS_LIB := $(NORTOS)/lib/gcc/m4f/nortos_cc13x2.a
DRIVERLIB := $(DEVP)/driverlib/bin/gcc/driverlib.lib

all: $(BUILD_DIR)/adsb978_cc13.bin

$(OBJS): ../components/rp_cc13xx_codec/fw_build_identity.h $(BUILD_DIR)/.firmware-build-number

$(BUILD_DIR)/.firmware-build-number: FORCE | $(BUILD_DIR)
	@python3 -c 'import pathlib,re,sys; p=pathlib.Path(sys.argv[1]); v=sys.argv[2]; assert re.fullmatch(r"0|[1-9][0-9]*",v) and int(v)<=4294967295; text=v+"\n"; p.write_text(text) if not p.exists() or p.read_text()!=text else None' "$@" "$(PK_FW_BUILD_NUMBER)"

FORCE:

$(BUILD_DIR):
	mkdir -p "$(BUILD_DIR)"

$(OVERLAY_MARKER): prepare_ti_sdk.py | $(BUILD_DIR)
	@[ -n "$(SDK_ARCHIVE)" ] || { echo "请先设置 SDK_ARCHIVE=<官方 SDK 压缩包的绝对路径>"; exit 2; }
	python3 prepare_ti_sdk.py "$(SDK_ARCHIVE)" "$(OVERLAY)"

$(BUILD_DIR)/%.o: %.c | $(BUILD_DIR) $(OVERLAY_MARKER)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/adsb978_cc13.elf: $(OBJS) $(RF_LIB) $(DRIVER_LIB) $(NORTOS_LIB) $(DRIVERLIB)
	$(CC) $(LDFLAGS) $(OBJS) -Wl,--start-group \
		$(RF_LIB) $(DRIVER_LIB) $(NORTOS_LIB) $(DRIVERLIB) \
		-lc -lm -lgcc -Wl,--end-group -o $@
	@python3 check_stack.py "$(BUILD_DIR)" "$(LINKER)"

$(BUILD_DIR)/adsb978_cc13.bin: $(BUILD_DIR)/adsb978_cc13.elf
	$(OBJCOPY) -O binary $< $@
	@python3 check_ccfg.py $@
	@shasum -a 256 $@ | cut -c1-16

clean:
	rm -rf build

.PHONY: all clean FORCE
