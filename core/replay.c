/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#include "replay.h"

#include <stddef.h>
#include <string.h>

void replay_init(replay_t *r)
{
    if (r != NULL) {
        memset(r, 0, sizeof(*r));
    }
}

/* Finds the entry for src, or a free / least recently used one for it. */
static replay_entry_t *entry_for(replay_t *r, uint16_t src, int *is_new)
{
    replay_entry_t *lru = &r->entry[0];
    for (uint32_t i = 0; i < REPLAY_MAX_SENDERS; i++) {
        replay_entry_t *e = &r->entry[i];
        if (e->used && e->src == src) {
            *is_new = 0;
            return e;
        }
        if (!e->used) {
            lru = e;                       /* a free slot beats any used one */
        } else if (lru->used && e->last_use < lru->last_use) {
            lru = e;
        }
    }
    /* Known limitation: when a sender is evicted, its old frames could be
     * accepted once more. 16 senders is enough for a small network. */
    *is_new = 1;
    return lru;
}

replay_result_t replay_check(replay_t *r, uint16_t src, uint32_t counter)
{
    if (r == NULL) {
        return REPLAY_TOO_OLD;
    }
    int is_new = 0;
    replay_entry_t *e = entry_for(r, src, &is_new);
    r->clock++;

    if (is_new) {
        e->used = 1;
        e->src = src;
        e->highest = counter;
        e->bitmap = 1u;
        e->last_use = r->clock;
        return REPLAY_ACCEPT;
    }

    if (counter > e->highest) {
        /* Newer than anything seen: slide the window forward. */
        uint32_t shift = counter - e->highest;
        e->bitmap = (shift >= REPLAY_WINDOW) ? 1u : ((e->bitmap << shift) | 1u);
        e->highest = counter;
        e->last_use = r->clock;
        return REPLAY_ACCEPT;
    }

    uint32_t age = e->highest - counter;
    if (age >= REPLAY_WINDOW) {
        return REPLAY_TOO_OLD;
    }
    uint32_t bit = 1u << age;
    if (e->bitmap & bit) {
        return REPLAY_DUPLICATE;
    }
    e->bitmap |= bit;                      /* late but new: accept once */
    e->last_use = r->clock;
    return REPLAY_ACCEPT;
}
