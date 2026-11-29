/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#ifndef BOOT_COUNTER_H
#define BOOT_COUNTER_H

/* A counter in flash that grows by one on every call (normally once per
 * boot). The encryption counter range of the node is derived from it, so
 * a nonce is never reused after a reset.
 *
 * Storage: the last 1 KB flash page (0x0800FC00 on a 64 KB STM32F103C8).
 * Values are written one after another into the page (256 slots), and
 * the page is erased only when it is full: 256 boots per erase cycle,
 * so the 10 000-cycle flash endurance gives millions of boots. */

#include <stdint.h>

typedef enum {
    BOOT_COUNTER_OK = 0,
    BOOT_COUNTER_ERR_FLASH = -1,     /* erase / program failed */
    BOOT_COUNTER_ERR_OVERLAP = -2    /* the firmware reaches into the page */
} boot_counter_status_t;

/* Increments the stored counter and returns the new value in *value. */
int boot_counter_next(uint32_t *value);

#endif /* BOOT_COUNTER_H */
