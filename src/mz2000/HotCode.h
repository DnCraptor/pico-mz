// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#if defined(PICO_ON_DEVICE) && PICO_ON_DEVICE
#define MZ_HOT(name) __attribute__((section(".time_critical.mz_" #name)))
#else
#define MZ_HOT(name)
#endif
