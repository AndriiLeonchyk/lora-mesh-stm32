/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#include "neighbor.h"

#include <stddef.h>
#include <string.h>

#include "packet.h"

/* Milliseconds since `then`, correct across the 32-bit tick wrap-around.
 * A `then` slightly AFTER `now` counts as age 0: on the board the main loop
 * reads the tick once and polls with it, but a HELLO received in the same
 * pass is stamped a millisecond later. Without this, the unsigned
 * difference wrapped to ~4 billion ms and the neighbor that had just been
 * heard was removed at once (seen on hardware, 2 Dec 2026). */
static uint32_t age_ms(uint32_t now_ms, uint32_t then_ms)
{
    int32_t diff = (int32_t)(now_ms - then_ms);
    return (diff > 0) ? (uint32_t)diff : 0u;
}

void neighbor_init(neighbor_table_t *t, uint32_t timeout_ms)
{
    if (t == NULL) {
        return;
    }
    memset(t, 0, sizeof(*t));
    t->timeout_ms = timeout_ms;
}

/* Index of addr in the table, or -1. */
static int find_index(const neighbor_table_t *t, uint16_t addr)
{
    for (uint32_t i = 0; i < NEIGHBOR_MAX; i++) {
        if (t->entry[i].used && t->entry[i].addr == addr) {
            return (int)i;
        }
    }
    return -1;
}

/* A free slot, or the neighbor heard longest ago if the table is full and
 * that neighbor has been silent for more than half the timeout; else NULL. */
static neighbor_t *slot_for_new(neighbor_table_t *t, uint32_t now_ms)
{
    neighbor_t *oldest = &t->entry[0];
    for (uint32_t i = 0; i < NEIGHBOR_MAX; i++) {
        neighbor_t *n = &t->entry[i];
        if (!n->used) {
            return n;
        }
        if (age_ms(now_ms, n->last_seen_ms) > age_ms(now_ms, oldest->last_seen_ms)) {
            oldest = n;
        }
    }
    return (age_ms(now_ms, oldest->last_seen_ms) > t->timeout_ms / 2u) ? oldest : NULL;
}

neighbor_result_t neighbor_on_hello(neighbor_table_t *t, uint16_t addr, uint16_t seq,
                                    int16_t rssi_dbm, int8_t snr_db, uint32_t now_ms)
{
    if (t == NULL || addr == 0u || addr == MESH_ADDR_BROADCAST) {
        return NEIGHBOR_ERR_ARGS;
    }

    int idx = find_index(t, addr);
    neighbor_t *n = (idx >= 0) ? &t->entry[idx] : NULL;
    neighbor_result_t result = NEIGHBOR_UPDATED;

    if (n == NULL) {
        n = slot_for_new(t, now_ms);
        if (n == NULL) {
            return NEIGHBOR_TABLE_FULL;
        }
        memset(n, 0, sizeof(*n));
        n->used = 1;
        n->addr = addr;
        n->first_seen_ms = now_ms;
        n->heard = 1;
        result = NEIGHBOR_NEW;
    } else {
        /* uint16_t arithmetic: seq 0 after 65535 is a gap of 1. */
        uint16_t gap = (uint16_t)(seq - n->last_seq);
        if (gap == 0u) {
            result = NEIGHBOR_REPEATED;
        } else {
            n->heard++;
            if (gap <= NEIGHBOR_MAX_SEQ_GAP) {
                n->missed += (uint32_t)gap - 1u;
            }
            /* A larger jump (or a step back) means the sender rebooted and
             * picked a new random start: no way to tell what was lost. */
        }
    }

    n->last_seq = seq;
    n->rssi_dbm = rssi_dbm;
    n->snr_db = snr_db;
    n->last_seen_ms = now_ms;
    return result;
}

uint32_t neighbor_expire(neighbor_table_t *t, uint32_t now_ms)
{
    uint32_t removed = 0;
    if (t == NULL) {
        return 0;
    }
    for (uint32_t i = 0; i < NEIGHBOR_MAX; i++) {
        neighbor_t *n = &t->entry[i];
        if (n->used && age_ms(now_ms, n->last_seen_ms) > t->timeout_ms) {
            n->used = 0;
            removed++;
        }
    }
    return removed;
}

uint32_t neighbor_count(const neighbor_table_t *t)
{
    uint32_t count = 0;
    if (t == NULL) {
        return 0;
    }
    for (uint32_t i = 0; i < NEIGHBOR_MAX; i++) {
        count += t->entry[i].used ? 1u : 0u;
    }
    return count;
}

const neighbor_t *neighbor_find(const neighbor_table_t *t, uint16_t addr)
{
    int idx = (t != NULL) ? find_index(t, addr) : -1;
    return (idx >= 0) ? &t->entry[idx] : NULL;
}

const neighbor_t *neighbor_at(const neighbor_table_t *t, uint32_t i)
{
    if (t == NULL || i >= NEIGHBOR_MAX || !t->entry[i].used) {
        return NULL;
    }
    return &t->entry[i];
}

uint8_t neighbor_link_percent(const neighbor_t *n)
{
    if (n == NULL) {
        return 0;
    }
    uint32_t total = n->heard + n->missed;
    if (total == 0u) {
        return 0;
    }
    return (uint8_t)((n->heard * 100u + total / 2u) / total);   /* rounded */
}
