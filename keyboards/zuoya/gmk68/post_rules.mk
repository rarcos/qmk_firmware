# The matrix is read by the ING916's key scanner (matrix.c) unless a keymap's
# rules.mk sets GMK68_KEYSCAN = no; then QMK scans the GPIOs itself.
GMK68_KEYSCAN ?= yes
ifeq ($(strip $(GMK68_KEYSCAN)), yes)
    CUSTOM_MATRIX = lite
    SRC += matrix.c
    OPT_DEFS += -DGMK68_KEYSCAN
endif
