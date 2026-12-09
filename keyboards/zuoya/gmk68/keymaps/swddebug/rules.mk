# Debug build: on a crash, assertion or ChibiOS halt, record it in
# ing916_crash and stop instead of jumping to the bootloader. A bootloader
# request (QK_BOOT, bootmagic) is recorded too, then jumps as usual.
OPT_DEFS += -DING916_RESCUE_STOP=TRUE
