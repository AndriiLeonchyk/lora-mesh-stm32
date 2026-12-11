/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#ifndef BOOT_COUNTER_H
#define BOOT_COUNTER_H

/* A counter in flash that grows by one on every call (normally once per
 * boot). The encryption counter range of the node is derived from it, so
 * a nonce is never reused after a reset.
 *
 * Storage: core/flash_log.c in two 1 KB pages (see flash_port.h). The
 * new value is always written BEFORE an old page is erased, so a power
 * cut at any moment cannot send the counter back (which would repeat
 * nonces). 85 values fit in a page; each page is erased once per 170
 * boots, far below the 10 000-cycle flash endurance.
 *
 * Older firmware kept plain 32-bit values in the page at 0x0800FC00. If
 * no record of the new format exists yet, the counter continues from the
 * last of those values. */

#include <stdint.h>

typedef enum {
    BOOT_COUNTER_OK = 0,
    BOOT_COUNTER_ERR_FLASH = -1,     /* erase / program failed */
    BOOT_COUNTER_ERR_OVERLAP = -2    /* the firmware reaches into the data pages */
} boot_counter_status_t;

/* Increments the stored counter and returns the new value in *value.
 * Use the value only if this returns BOOT_COUNTER_OK. */
int boot_counter_next(uint32_t *value);

#endif /* BOOT_COUNTER_H */
