# The matrix is read by the ING916's key scanner (matrix.c) unless a keymap's
# rules.mk sets GMK68_KEYSCAN = no; then QMK scans the GPIOs itself.
GMK68_KEYSCAN ?= yes
ifeq ($(strip $(GMK68_KEYSCAN)), yes)
    CUSTOM_MATRIX = lite
    SRC += matrix.c
    OPT_DEFS += -DGMK68_KEYSCAN
endif

# 2.4 GHz mode with the stock dongle (gmk68_2p4g*.c, wireless.md). It runs on
# INGCHIPS's 2.4G library, which has no licence and is not part of QMK: it is
# built only when GMK68_2P4G_LIB_DIR names a local copy of the library's lib/
# directory (BLE_2P4G_Switch.lib and ing_2p4g.h, from
# github.com/ingchips/ing_2_4g_ref_imp), e.g.
#     make zuoya/gmk68:default GMK68_2P4G_LIB_DIR=/path/to/ing_2_4g_ref_imp/lib
# The library's ing_2p4g.o is extracted into the build directory, its RAM code
# section renamed to the port's (.ram_code -> .ramtext, copied to RAM by the
# startup code), and linked.
ifneq ($(strip $(GMK68_2P4G_LIB_DIR)),)
    GMK68_2P4G_LIB := $(GMK68_2P4G_LIB_DIR)/BLE_2P4G_Switch.lib
    ifeq ($(wildcard $(GMK68_2P4G_LIB)),)
        $(error GMK68_2P4G_LIB_DIR: $(GMK68_2P4G_LIB) not found)
    endif
    OPT_DEFS += -DGMK68_2P4G_ENABLE -DNO_USB_STARTUP_CHECK
    SRC += gmk68_2p4g.c gmk68_2p4g_link.c
    EXTRAINCDIRS += $(GMK68_2P4G_LIB_DIR)
    GMK68_2P4G_OBJ := $(BUILD_DIR)/ing2p4g/ing_2p4g.o
    EXTRALDFLAGS += $(GMK68_2P4G_OBJ)

$(GMK68_2P4G_OBJ): $(GMK68_2P4G_LIB)
	@mkdir -p $(dir $@)
	cd $(dir $@) && $(AR) x $(abspath $<) ing_2p4g.o
	$(OBJCOPY) --rename-section .ram_code=.ramtext $@ $@

$(BUILD_DIR)/$(TARGET).elf: $(GMK68_2P4G_OBJ)
endif
