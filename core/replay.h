/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#ifndef MESH_REPLAY_H
#define MESH_REPLAY_H

/* Replay protection with a sliding window per sender (as in IPsec, RFC 4303).
 *
 * An attacker who records a valid encrypted frame cannot read or change
 * it, but could send it again later. Every secure frame carries a counter
 * that the sender never reuses. For each sender we keep the highest
 * counter accepted and a 32-bit bitmap of the counters just below it, so
 * frames that arrive a little out of order (different paths through the
 * mesh) are still accepted, but each counter only once.
 *
 * Call replay_check() only AFTER the frame's tag has been verified,
 * otherwise forged frames could push the window forward. */

#include <stdint.h>

#define REPLAY_MAX_SENDERS  16u    /* senders remembered (least recently used is evicted) */
#define REPLAY_WINDOW       32u    /* how far back a late frame is still accepted */

typedef struct {
    uint8_t  used;
    uint16_t src;
    uint32_t highest;     /* highest counter accepted from src */
    uint32_t bitmap;      /* bit i set = counter (highest - i) already seen */
    uint32_t last_use;    /* for least-recently-used eviction */
} replay_entry_t;

typedef struct {
    replay_entry_t entry[REPLAY_MAX_SENDERS];
    uint32_t       clock;
} replay_t;

typedef enum {
    REPLAY_ACCEPT = 0,
    REPLAY_DUPLICATE,     /* this counter was already accepted */
    REPLAY_TOO_OLD        /* older than the window: cannot tell, reject */
} replay_result_t;

void replay_init(replay_t *r);

/* Checks (src, counter) and records it if accepted. */
replay_result_t replay_check(replay_t *r, uint16_t src, uint32_t counter);

#endif /* MESH_REPLAY_H */
