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
        e->saved = 0;
        e->saved_valid = 0;            /* checkpoint the new sender soon */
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

/* ---- Persistence ---- */

static uint32_t collect(const replay_t *r, replay_checkpoint_t *out, uint32_t max, int only_due)
{
    if (r == NULL || out == NULL) {
        return 0;
    }
    uint32_t n = 0;
    for (uint32_t i = 0; i < REPLAY_MAX_SENDERS && n < max; i++) {
        const replay_entry_t *e = &r->entry[i];
        if (!e->used) {
            continue;
        }
        if (only_due && e->saved_valid && e->highest - e->saved < REPLAY_SAVE_STEP) {
            continue;
        }
        out[n].src = e->src;
        out[n].highest = e->highest;
        n++;
    }
    return n;
}

uint32_t replay_due(const replay_t *r, replay_checkpoint_t *out, uint32_t max)
{
    return collect(r, out, max, 1);
}

uint32_t replay_all(const replay_t *r, replay_checkpoint_t *out, uint32_t max)
{
    return collect(r, out, max, 0);
}

static replay_entry_t *find(replay_t *r, uint16_t src)
{
    for (uint32_t i = 0; i < REPLAY_MAX_SENDERS; i++) {
        if (r->entry[i].used && r->entry[i].src == src) {
            return &r->entry[i];
        }
    }
    return NULL;
}

void replay_mark_saved(replay_t *r, uint16_t src, uint32_t highest)
{
    if (r == NULL) {
        return;
    }
    replay_entry_t *e = find(r, src);
    if (e != NULL && (!e->saved_valid || highest > e->saved)) {
        e->saved = highest;
        e->saved_valid = 1;
    }
}

void replay_restore(replay_t *r, uint16_t src, uint32_t highest)
{
    if (r == NULL) {
        return;
    }
    /* Counters up to checkpoint + step - 1 may have been accepted before
     * the reset; saturate instead of wrapping around. */
    uint32_t seen = (highest > UINT32_MAX - (REPLAY_SAVE_STEP - 1u))
                    ? UINT32_MAX : highest + (REPLAY_SAVE_STEP - 1u);
    int is_new = 0;
    replay_entry_t *e = entry_for(r, src, &is_new);
    r->clock++;
    if (!is_new && e->highest >= seen) {
        return;                        /* the table already knows more */
    }
    e->used = 1;
    e->src = src;
    e->highest = seen;
    e->bitmap = 0xFFFFFFFFu;           /* the whole window counts as seen */
    e->last_use = r->clock;
    /* The flash already holds this checkpoint, nothing to save again. */
    if (!e->saved_valid || highest > e->saved) {
        e->saved = highest;
    }
    e->saved_valid = 1;
}
