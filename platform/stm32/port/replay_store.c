/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#include "replay_store.h"

#include <stddef.h>

#include "flash_log.h"
#include "flash_port.h"

#define CHECKPOINT_WORDS 2u          /* src, highest counter */

static flash_log_t store_log;
static uint8_t     mounted;
static replay_t   *table;            /* the table the compaction copies from */

static int append_checkpoint(flash_log_t *l, const replay_checkpoint_t *cp)
{
    uint32_t rec[CHECKPOINT_WORDS] = { cp->src, cp->highest };
    int rc = flash_log_append(l, rec);
    if (rc == FLASH_LOG_OK) {
        replay_mark_saved(table, cp->src, cp->highest);
    }
    return rc;
}

/* After a page switch: copy every sender of the table into the new page,
 * because the old page will be erased at the next switch. */
static int compact(void *user, flash_log_t *l)
{
    (void)user;
    replay_checkpoint_t all[REPLAY_MAX_SENDERS];
    uint32_t n = replay_all(table, all, REPLAY_MAX_SENDERS);
    for (uint32_t i = 0; i < n; i++) {
        int rc = append_checkpoint(l, &all[i]);
        if (rc != FLASH_LOG_OK) {
            return rc;
        }
    }
    return FLASH_LOG_OK;
}

typedef struct {
    replay_t *r;
    uint32_t  records;
} load_ctx_t;

static void load_visit(void *user, uint32_t seq, const uint32_t *data)
{
    (void)seq;
    load_ctx_t *c = user;
    if (data[0] > 0xFFFFu) {
        return;                      /* not a 16-bit address: ignore */
    }
    replay_restore(c->r, (uint16_t)data[0], data[1]);
    c->records++;
}

int replay_store_load(replay_t *r, uint32_t *loaded)
{
    if (loaded != NULL) {
        *loaded = 0;
    }
    if (r == NULL) {
        return REPLAY_STORE_ERR_FLASH;
    }
    if (!flash_port_data_area_free()) {
        return REPLAY_STORE_ERR_OVERLAP;
    }
    table = r;
    if (flash_log_mount(&store_log, flash_port_ops(), FLASH_PORT_REPLAY_PAGE_A,
                        FLASH_PORT_REPLAY_PAGE_B, FLASH_PORT_PAGE_SIZE,
                        CHECKPOINT_WORDS, compact, NULL) != FLASH_LOG_OK) {
        return REPLAY_STORE_ERR_FLASH;
    }
    mounted = 1;
    load_ctx_t c = { r, 0 };
    flash_log_visit(&store_log, load_visit, &c);
    if (loaded != NULL) {
        replay_checkpoint_t all[REPLAY_MAX_SENDERS];
        *loaded = replay_all(r, all, REPLAY_MAX_SENDERS);
    }
    return REPLAY_STORE_OK;
}

int replay_store_save_due(replay_t *r)
{
    if (!mounted || r == NULL || r != table) {
        return REPLAY_STORE_ERR_FLASH;
    }
    replay_checkpoint_t due[REPLAY_MAX_SENDERS];
    uint32_t n = replay_due(r, due, REPLAY_MAX_SENDERS);
    for (uint32_t i = 0; i < n; i++) {
        if (append_checkpoint(&store_log, &due[i]) != FLASH_LOG_OK) {
            return REPLAY_STORE_ERR_FLASH;
        }
    }
    return REPLAY_STORE_OK;
}
