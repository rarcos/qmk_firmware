# The matrix is read by the ING916's key scanner (matrix.c) unless a keymap's
# rules.mk sets GMK68_KEYSCAN = no; then QMK scans the GPIOs itself.
GMK68_KEYSCAN ?= yes
ifeq ($(strip $(GMK68_KEYSCAN)), yes)
    CUSTOM_MATRIX = lite
    SRC += matrix.c
    OPT_DEFS += -DGMK68_KEYSCAN
endif

# Wireless modes (gmk68_wireless.c, wireless.md), each optional.
#
# Bluetooth LE (gmk68_ble.c) uses the BLE host in the platform binary through
# the SDK's headers in lib/chibios-ing916, no closed library:
#     make zuoya/gmk68:default GMK68_BLUETOOTH=yes
# It keeps its bonds in QMK's keyboard datablock (gmk68_store.h).
#
# 2.4 GHz with the stock dongle (gmk68_2p4g_link.c) runs on the ChibiOS
# port's open driver for INGCHIPS's proprietary 2.4 GHz mode
# (ing916_2p4g.c):
#     make zuoya/gmk68:default GMK68_2P4G=yes
# or, for comparison, on INGCHIPS's 2.4G library, which has no licence and is
# not part of QMK: when GMK68_2P4G_LIB_DIR names a local copy of the
# library's lib/ directory (BLE_2P4G_Switch.lib and ing_2p4g.h, from
# github.com/ingchips/ing_2_4g_ref_imp), e.g.
#     make zuoya/gmk68:default GMK68_2P4G_LIB_DIR=/path/to/ing_2_4g_ref_imp/lib
# The library's ing_2p4g.o is extracted into the build directory, its RAM code
# section renamed to the port's (.ram_code -> .ramtext, copied to RAM by the
# startup code), and linked.
ifeq ($(strip $(GMK68_BLUETOOTH)), yes)
    OPT_DEFS += -DGMK68_BLE_ENABLE -DEECONFIG_KB_DATA_SIZE=1088
    SRC += gmk68_ble.c $(ING916_PORT)/os/common/ext/INGCHIPS/src/Tools/att_db_util.c
    GMK68_WIRELESS := yes
endif

ifneq ($(strip $(GMK68_2P4G_LIB_DIR)),)
    GMK68_2P4G_LIB := $(GMK68_2P4G_LIB_DIR)/BLE_2P4G_Switch.lib
    ifeq ($(wildcard $(GMK68_2P4G_LIB)),)
        $(error GMK68_2P4G_LIB_DIR: $(GMK68_2P4G_LIB) not found)
    endif
    GMK68_2P4G := yes
    OPT_DEFS += -DGMK68_2P4G_CLOSED_LIB
    EXTRAINCDIRS += $(GMK68_2P4G_LIB_DIR)
    GMK68_2P4G_OBJ := $(BUILD_DIR)/ing2p4g/ing_2p4g.o
    EXTRALDFLAGS += $(GMK68_2P4G_OBJ)

$(GMK68_2P4G_OBJ): $(GMK68_2P4G_LIB)
	@mkdir -p $(dir $@)
	cd $(dir $@) && $(AR) x $(abspath $<) ing_2p4g.o
	$(OBJCOPY) --rename-section .ram_code=.ramtext $@ $@

$(BUILD_DIR)/$(TARGET).elf: $(GMK68_2P4G_OBJ)
endif

ifeq ($(strip $(GMK68_2P4G)), yes)
    OPT_DEFS += -DGMK68_2P4G_ENABLE
    SRC += gmk68_2p4g_link.c
    GMK68_WIRELESS := yes
endif

# Wireless builds also get the battery level and power saving
# (gmk68_power.c): on battery QMK's main loop leaves the CPU idle between
# scans, and ChibiOS's idle thread waits for interrupts (WFI, QMK's default).
# The platform's BLE host thread idles up to 16 ticks instead of the port's
# default 1: the platform wakes it when the controller has work (tested on
# the keyboard, wireless.md).
ifeq ($(strip $(GMK68_WIRELESS)), yes)
    OPT_DEFS += -DGMK68_WIRELESS_ENABLE -DNO_USB_STARTUP_CHECK -DING916_BLE_HOST_IDLE_TICKS=16U
    SRC += gmk68_wireless.c gmk68_radio.c gmk68_power.c gmk68_adc.c
endif
