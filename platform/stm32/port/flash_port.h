/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#ifndef FLASH_PORT_H
#define FLASH_PORT_H

/* STM32F103 internal flash for core/flash_log.c.
 *
 * Map of the last 4 KB of a 64 KB STM32F103C8 (1 KB pages):
 *   0x0800F000, 0x0800F400  replay checkpoints, pages A / B (replay_store.c)
 *   0x0800F800, 0x0800FC00  boot counter, pages A / B (boot_counter.c)
 * The firmware itself must end before FLASH_PORT_DATA_START. */

#include <stdint.h>

#include "flash_log.h"

#define FLASH_PORT_PAGE_SIZE     0x400u
#define FLASH_PORT_DATA_START    0x0800F000u

#define FLASH_PORT_REPLAY_PAGE_A 0x0800F000u
#define FLASH_PORT_REPLAY_PAGE_B 0x0800F400u
#define FLASH_PORT_BOOT_PAGE_A   0x0800F800u
#define FLASH_PORT_BOOT_PAGE_B   0x0800FC00u   /* also the old single boot counter page */

/* Flash access through the HAL (unlock, program / erase, lock). */
const flash_ops_t *flash_port_ops(void);

/* 1 if the firmware image ends before FLASH_PORT_DATA_START, so the data
 * pages can be erased without destroying code. */
int flash_port_data_area_free(void);

#endif /* FLASH_PORT_H */
