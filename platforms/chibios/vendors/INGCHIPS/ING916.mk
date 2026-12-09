#
# INGCHIPS ING916 (ING9168x) specific build steps
##############################################################################
# The firmware is an app for the INGCHIPS platform binary that is already in
# flash: it links against the platform's API at fixed addresses, and is
# flashed in the vendor update format by the keyboard's own USB bootloader.

PLATFORM_INGCHIPS_PATH := $(PLATFORM_PATH)/$(PLATFORM_KEY)/vendors/$(MCU_FAMILY)
EXTRAINCDIRS += $(PLATFORM_INGCHIPS_PATH)

# ING916 drivers (WS2812 over the AHB SPI controller)
COMMON_VPATH += $(PLATFORM_PATH)/$(PLATFORM_KEY)/$(DRIVER_DIR)/vendor/$(MCU_FAMILY)/$(MCU_SERIES)

# Defines the port's SDK headers need
OPT_DEFS += $(PLATFORMDEFS_ING916)

# Linker script with the platform binary's API, from the bundle's apis.json.
# The port's linker script includes it by name.
ING916_GEN_DIR       := $(BUILD_DIR)/ing916
ING916_PLATFORM_SYMS := $(ING916_GEN_DIR)/platform_syms.ld
LDFLAGS += -L$(ING916_GEN_DIR)

$(ING916_PLATFORM_SYMS): $(ING916_BUNDLE)/apis.json $(ING916_PORT)/tools/apis2ld.py
	@mkdir -p $(dir $@)
	$(eval CMD=python3 -I $(ING916_PORT)/tools/apis2ld.py $< $@ > /dev/null)
	@$(SILENT) || printf "Generating platform API linker script $@" | $(AWK_CMD)
	@$(BUILD_CMD)

$(BUILD_DIR)/$(TARGET).elf: $(ING916_PLATFORM_SYMS)

# Update file for gmk68flash.py and the vendor updater: the 128-byte INGCHIPS
# header + the app. Set ING916_UPDATE_TEMPLATE to an update file the keyboard
# accepts to take the header's fixed fields from it.
ING916_UPDATE := $(BUILD_DIR)/$(TARGET)_update.bin
ING916_MKUPDATE_FLAGS := $(if $(ING916_UPDATE_TEMPLATE),--template $(ING916_UPDATE_TEMPLATE))

$(ING916_UPDATE): $(BUILD_DIR)/$(TARGET).bin $(ING916_PORT)/tools/mkupdate.py
	$(eval CMD=python3 -I $(ING916_PORT)/tools/mkupdate.py $(ING916_MKUPDATE_FLAGS) $< $@ > /dev/null)
	@$(SILENT) || printf "Creating update file $@" | $(AWK_CMD)
	@$(BUILD_CMD)

.PHONY: ing916_update
ing916_update: $(ING916_UPDATE) cpfirmware_qmk
	$(SILENT) || printf "Copying $(TARGET)_update.bin to qmk_firmware folder" | $(AWK_CMD)
	$(COPY) $(ING916_UPDATE) $(TARGET)_update.bin && $(PRINT_OK)

cpfirmware: ing916_update
