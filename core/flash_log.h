/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#ifndef MESH_FLASH_LOG_H
#define MESH_FLASH_LOG_H

/* Power-loss safe record log in two flash pages ("A/B pages").
 *
 * Problem it solves: flash can only be erased a whole page at a time. If
 * a value lives in one page, updating it means "erase, then write". When
 * power is lost between the two steps, the old value is gone and the new
 * one is not there yet. For the encryption counter this means it starts
 * again from 0, so nonces repeat with the same key.
 *
 * Rule used here: write the new data first, erase old data only after.
 *   - Records are appended to the active page, one after another; a page
 *     is never erased while it holds the newest data.
 *   - When the active page is full, the OTHER page (older data only) is
 *     erased, the current state is copied into it ("compaction"), and it
 *     becomes the active page. The full page stays untouched until the
 *     next switch.
 *   - Each record carries a sequence number and a CRC-32. A record torn
 *     by a power cut fails the CRC and is ignored; the newest valid
 *     record wins.
 * Whatever step the power is lost at, at least one complete copy of the
 * newest saved state stays in flash. tests/test_flash_log.c cuts the
 * power at every single flash operation to check this.
 *
 * Record layout (32-bit words): | seq | data[0..n-1] | crc32 |
 *
 * Pure C: the flash itself is reached through flash_ops_t, so the same
 * code runs on the STM32 (HAL) and in host tests (a RAM fake). */

#include <stdint.h>

#define FLASH_LOG_MAX_DATA_WORDS  4u
#define FLASH_LOG_ERASED_WORD     0xFFFFFFFFu

typedef enum {
    FLASH_LOG_OK        =  0,
    FLASH_LOG_ERR_ARGS  = -1,   /* NULL, bad page size or record size */
    FLASH_LOG_ERR_FLASH = -2,   /* erase / program / verify failed */
    FLASH_LOG_ERR_FULL  = -3    /* compaction does not fit in one page */
} flash_log_status_t;

/* Flash access. Return 0 on success. program_word is only called on
 * erased words. */
typedef struct {
    void     *ctx;
    uint32_t (*read_word)(void *ctx, uint32_t addr);
    int      (*program_word)(void *ctx, uint32_t addr, uint32_t value);
    int      (*erase_page)(void *ctx, uint32_t addr);
} flash_ops_t;

typedef struct flash_log flash_log_t;

/* Called after a page switch: must append the CURRENT state (every value
 * that has to survive) with flash_log_append(). May be NULL when every
 * record already holds the whole state (e.g. a single counter). */
typedef int (*flash_log_compact_fn)(void *user, flash_log_t *log);

/* Called for every valid record found in flash. */
typedef void (*flash_log_visit_fn)(void *user, uint32_t seq, const uint32_t *data);

struct flash_log {
    const flash_ops_t   *ops;
    uint32_t             page_addr[2];
    uint32_t             page_size;     /* bytes, a multiple of 4 */
    uint32_t             data_words;    /* data words per record */
    flash_log_compact_fn compact;
    void                *compact_user;
    uint8_t              active;        /* page that records go to */
    uint8_t              compacting;    /* inside a page switch */
    uint8_t              blank;         /* no valid record in flash yet */
    uint32_t             next_slot;     /* first free record slot in the active page */
    uint32_t             next_seq;
};

/* Scans both pages: finds the active page, the next free slot and the
 * next sequence number. Does not write to flash. */
int flash_log_mount(flash_log_t *log, const flash_ops_t *ops,
                    uint32_t page_a, uint32_t page_b, uint32_t page_size,
                    uint32_t data_words,
                    flash_log_compact_fn compact, void *compact_user);

/* 1 if no valid record was found at mount (first start, or a full erase). */
int flash_log_is_blank(const flash_log_t *log);

/* Calls visit for every valid record in both pages (older and newer). */
void flash_log_visit(const flash_log_t *log, flash_log_visit_fn visit, void *user);

/* Appends one record of data_words words. Switches pages when needed. */
int flash_log_append(flash_log_t *log, const uint32_t *data);

/* Record slots per page (how many appends fit before a page switch). */
uint32_t flash_log_slots_per_page(const flash_log_t *log);

#endif /* MESH_FLASH_LOG_H */
