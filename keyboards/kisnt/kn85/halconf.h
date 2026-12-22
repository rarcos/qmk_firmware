// Copyright 2026 Ricardo Arcos (@rarcos)
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

/* UART2 link to the CH582F radio */
#define HAL_USE_SERIAL TRUE
#define SERIAL_BUFFERS_SIZE 64

#include_next <halconf.h>
