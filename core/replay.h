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
 * otherwise forged frames could push the window forward.
 *
 * Surviving a reboot of the RECEIVER: the table lives in RAM, so after a
 * reset it is empty and a frame recorded yesterday would be accepted as
 * new. The platform therefore saves a checkpoint (src, highest counter)
 * to flash whenever a sender's counter moved REPLAY_SAVE_STEP or more
 * since its last checkpoint (and on the first frame of a new sender), and
 * loads the checkpoints at boot with replay_restore().
 *
 * Every counter accepted before the reset is below checkpoint +
 * REPLAY_SAVE_STEP, so restore marks everything up to there as seen:
 * no old frame gets in. The price: after a reboot of the receiver up to
 * REPLAY_SAVE_STEP - 1 NEW frames of each sender are dropped as well.
 * A bigger step = fewer flash writes, more frames lost after a reboot. */

#include <stdint.h>

#define REPLAY_MAX_SENDERS  16u    /* senders remembered (least recently used is evicted) */
#define REPLAY_WINDOW       32u    /* how far back a late frame is still accepted */
#define REPLAY_SAVE_STEP    16u    /* checkpoint every 16 counters per sender (<= REPLAY_WINDOW) */

typedef struct {
    uint8_t  used;
    uint16_t src;
    uint32_t highest;     /* highest counter accepted from src */
    uint32_t bitmap;      /* bit i set = counter (highest - i) already seen */
    uint32_t last_use;    /* for least-recently-used eviction */
    uint32_t saved;       /* highest counter in the last checkpoint */
    uint8_t  saved_valid; /* 0: no checkpoint for this sender yet */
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

/* ---- Persistence (see the comment at the top) ---- */

typedef struct {
    uint16_t src;
    uint32_t highest;
} replay_checkpoint_t;

/* Senders that need a new checkpoint. Writes up to max of them into out
 * and returns how many. */
uint32_t replay_due(const replay_t *r, replay_checkpoint_t *out, uint32_t max);

/* All senders in the table (to rewrite the whole state after a flash page
 * switch). */
uint32_t replay_all(const replay_t *r, replay_checkpoint_t *out, uint32_t max);

/* Call after the checkpoint (src, highest) was stored in flash. */
void replay_mark_saved(replay_t *r, uint16_t src, uint32_t highest);

/* Loads a checkpoint at boot: every counter of src up to
 * highest + REPLAY_SAVE_STEP - 1 counts as already seen. If src is
 * already known, the higher of the two positions is kept. */
void replay_restore(replay_t *r, uint16_t src, uint32_t highest);

#endif /* MESH_REPLAY_H */
