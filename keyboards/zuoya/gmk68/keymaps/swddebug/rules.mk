# Debug build: on a crash, assertion, ChibiOS halt or bootloader request,
# record it in ing916_crash and stop instead of jumping to the bootloader.
OPT_DEFS += -DING916_RESCUE_STOP=TRUE
