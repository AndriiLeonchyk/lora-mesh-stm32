/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#include "flash_log.h"

#include <stddef.h>

#define WORD_SIZE        4u
#define RECORD_OVERHEAD  2u      /* seq + crc */
#define CRC32_INIT       0xFFFFFFFFu
#define CRC32_POLY       0xEDB88320u   /* CRC-32 (IEEE 802.3), reflected */

static uint32_t crc32_word(uint32_t crc, uint32_t word)
{
    for (uint32_t byte = 0; byte < WORD_SIZE; byte++) {
        crc ^= (word >> (8u * byte)) & 0xFFu;      /* little-endian byte order */
        for (uint32_t bit = 0; bit < 8u; bit++) {
            crc = (crc & 1u) ? ((crc >> 1) ^ CRC32_POLY) : (crc >> 1);
        }
    }
    return crc;
}

static uint32_t record_crc(uint32_t seq, const uint32_t *data, uint32_t n)
{
    uint32_t crc = crc32_word(CRC32_INIT, seq);
    for (uint32_t i = 0; i < n; i++) {
        crc = crc32_word(crc, data[i]);
    }
    return ~crc;
}

static uint32_t record_words(const flash_log_t *log)
{
    return log->data_words + RECORD_OVERHEAD;
}

uint32_t flash_log_slots_per_page(const flash_log_t *log)
{
    if (log == NULL || log->data_words == 0u) {
        return 0;
    }
    return (log->page_size / WORD_SIZE) / record_words(log);
}

static uint32_t slot_addr(const flash_log_t *log, uint8_t page, uint32_t slot)
{
    return log->page_addr[page] + slot * record_words(log) * WORD_SIZE;
}

/* Reads one slot. Returns 1 if it holds a valid record (seq and data
 * filled in); sets *erased if every word of the slot is still erased. */
static int read_slot(const flash_log_t *log, uint8_t page, uint32_t slot,
                     uint32_t *seq, uint32_t data[FLASH_LOG_MAX_DATA_WORDS], int *erased)
{
    uint32_t addr = slot_addr(log, page, slot);
    uint32_t words[FLASH_LOG_MAX_DATA_WORDS + RECORD_OVERHEAD];
    uint32_t n = record_words(log);
    *erased = 1;
    for (uint32_t i = 0; i < n; i++) {
        words[i] = log->ops->read_word(log->ops->ctx, addr + i * WORD_SIZE);
        if (words[i] != FLASH_LOG_ERASED_WORD) {
            *erased = 0;
        }
    }
    if (*erased) {
        return 0;
    }
    if (words[n - 1u] != record_crc(words[0], &words[1], log->data_words)) {
        return 0;                       /* torn by a power cut, or garbage */
    }
    *seq = words[0];
    for (uint32_t i = 0; i < log->data_words; i++) {
        data[i] = words[1u + i];
    }
    return 1;
}

int flash_log_mount(flash_log_t *log, const flash_ops_t *ops,
                    uint32_t page_a, uint32_t page_b, uint32_t page_size,
                    uint32_t data_words,
                    flash_log_compact_fn compact, void *compact_user)
{
    if (log == NULL || ops == NULL || ops->read_word == NULL || ops->program_word == NULL ||
        ops->erase_page == NULL || data_words == 0u || data_words > FLASH_LOG_MAX_DATA_WORDS ||
        page_size % WORD_SIZE != 0u || page_a == page_b) {
        return FLASH_LOG_ERR_ARGS;
    }
    log->ops = ops;
    log->page_addr[0] = page_a;
    log->page_addr[1] = page_b;
    log->page_size = page_size;
    log->data_words = data_words;
    log->compact = compact;
    log->compact_user = compact_user;
    log->compacting = 0;
    uint32_t slots = flash_log_slots_per_page(log);
    if (slots == 0u) {
        return FLASH_LOG_ERR_ARGS;
    }

    int found = 0;
    uint32_t best_seq = 0;
    uint8_t best_page = 0;
    uint32_t used_end[2] = { 0, 0 };    /* 1 + index of the last non-erased slot */
    for (uint8_t page = 0; page < 2u; page++) {
        for (uint32_t slot = 0; slot < slots; slot++) {
            uint32_t seq = 0;
            uint32_t data[FLASH_LOG_MAX_DATA_WORDS];
            int erased = 0;
            int valid = read_slot(log, page, slot, &seq, data, &erased);
            if (!erased) {
                used_end[page] = slot + 1u;
            }
            if (valid && (!found || seq > best_seq)) {
                found = 1;
                best_seq = seq;
                best_page = page;
            }
        }
    }

    log->blank = (uint8_t)!found;
    log->active = best_page;
    log->next_slot = used_end[best_page];   /* never write over a used slot */
    log->next_seq = found ? best_seq + 1u : 1u;
    return FLASH_LOG_OK;
}

int flash_log_is_blank(const flash_log_t *log)
{
    return (log != NULL) ? (int)log->blank : 1;
}

void flash_log_visit(const flash_log_t *log, flash_log_visit_fn visit, void *user)
{
    if (log == NULL || log->ops == NULL || visit == NULL) {
        return;
    }
    uint32_t slots = flash_log_slots_per_page(log);
    for (uint8_t page = 0; page < 2u; page++) {
        for (uint32_t slot = 0; slot < slots; slot++) {
            uint32_t seq = 0;
            uint32_t data[FLASH_LOG_MAX_DATA_WORDS];
            int erased = 0;
            if (read_slot(log, page, slot, &seq, data, &erased)) {
                visit(user, seq, data);
            }
        }
    }
}

/* Programs one record and reads it back. */
static int write_record(flash_log_t *log, const uint32_t *data)
{
    uint32_t addr = slot_addr(log, log->active, log->next_slot);
    uint32_t seq = log->next_seq;
    uint32_t n = record_words(log);
    uint32_t words[FLASH_LOG_MAX_DATA_WORDS + RECORD_OVERHEAD];
    words[0] = seq;
    for (uint32_t i = 0; i < log->data_words; i++) {
        words[1u + i] = data[i];
    }
    words[n - 1u] = record_crc(seq, data, log->data_words);

    /* The slot is used from now on, even if programming fails half way. */
    log->next_slot++;
    log->next_seq++;
    for (uint32_t i = 0; i < n; i++) {
        if (log->ops->program_word(log->ops->ctx, addr + i * WORD_SIZE, words[i]) != 0) {
            return FLASH_LOG_ERR_FLASH;
        }
    }
    for (uint32_t i = 0; i < n; i++) {
        if (log->ops->read_word(log->ops->ctx, addr + i * WORD_SIZE) != words[i]) {
            return FLASH_LOG_ERR_FLASH;
        }
    }
    return FLASH_LOG_OK;
}

/* The active page is full: erase the OTHER page (it only holds data that
 * is older than the active page), make it active and copy the current
 * state into it. The full page is left as it is. */
static int switch_page(flash_log_t *log)
{
    if (log->compacting) {
        return FLASH_LOG_ERR_FULL;      /* the state alone does not fit a page */
    }
    uint8_t other = (uint8_t)(1u - log->active);
    if (log->ops->erase_page(log->ops->ctx, log->page_addr[other]) != 0) {
        return FLASH_LOG_ERR_FLASH;
    }
    log->active = other;
    log->next_slot = 0;
    if (log->compact == NULL) {
        return FLASH_LOG_OK;
    }
    log->compacting = 1;
    int rc = log->compact(log->compact_user, log);
    log->compacting = 0;
    return rc;
}

int flash_log_append(flash_log_t *log, const uint32_t *data)
{
    if (log == NULL || log->ops == NULL || data == NULL) {
        return FLASH_LOG_ERR_ARGS;
    }
    if (log->blank) {
        /* Nothing valid in flash: start from a clean page A. Page B is
         * left alone (the platform may still read old data from it). */
        if (log->ops->erase_page(log->ops->ctx, log->page_addr[0]) != 0) {
            return FLASH_LOG_ERR_FLASH;
        }
        log->active = 0;
        log->next_slot = 0;
        log->blank = 0;
    }
    if (log->next_slot >= flash_log_slots_per_page(log)) {
        int rc = switch_page(log);
        if (rc != FLASH_LOG_OK) {
            return rc;
        }
    }
    return write_record(log, data);
}
