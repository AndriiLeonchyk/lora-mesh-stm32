/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#include "boot_counter.h"

#include <stddef.h>

#include "flash_log.h"
#include "flash_port.h"

#define BOOT_DATA_WORDS   1u
#define LEGACY_SLOTS      (FLASH_PORT_PAGE_SIZE / sizeof(uint32_t))

static void max_visit(void *user, uint32_t seq, const uint32_t *data)
{
    (void)seq;
    uint32_t *max = user;
    if (data[0] > *max) {
        *max = data[0];
    }
}

/* Old format (before the two-page log): plain values one after another in
 * page B, the newest in the last programmed word. */
static uint32_t legacy_value(const flash_ops_t *ops)
{
    uint32_t value = 0;
    for (uint32_t slot = 0; slot < LEGACY_SLOTS; slot++) {
        uint32_t w = ops->read_word(ops->ctx, FLASH_PORT_BOOT_PAGE_B + slot * sizeof(uint32_t));
        if (w == FLASH_LOG_ERASED_WORD) {
            break;
        }
        value = w;
    }
    return value;
}

int boot_counter_next(uint32_t *value)
{
    if (value == NULL) {
        return BOOT_COUNTER_ERR_FLASH;
    }
    if (!flash_port_data_area_free()) {
        return BOOT_COUNTER_ERR_OVERLAP;
    }
    const flash_ops_t *ops = flash_port_ops();
    flash_log_t boot_log;
    /* One record holds the whole state, so no compaction is needed: after
     * a page switch the new record alone is the newest value. */
    if (flash_log_mount(&boot_log, ops, FLASH_PORT_BOOT_PAGE_A, FLASH_PORT_BOOT_PAGE_B,
                        FLASH_PORT_PAGE_SIZE, BOOT_DATA_WORDS, NULL, NULL) != FLASH_LOG_OK) {
        return BOOT_COUNTER_ERR_FLASH;
    }
    uint32_t current = 0;
    if (flash_log_is_blank(&boot_log)) {
        current = legacy_value(ops);   /* first boot after the update */
    } else {
        flash_log_visit(&boot_log, max_visit, &current);
    }
    uint32_t next = current + 1u;
    if (flash_log_append(&boot_log, &next) != FLASH_LOG_OK) {
        return BOOT_COUNTER_ERR_FLASH;
    }
    *value = next;
    return BOOT_COUNTER_OK;
}
