/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#ifndef REPLAY_STORE_H
#define REPLAY_STORE_H

/* Keeps the replay table (core/replay.c) across reboots of this node.
 *
 * Without it the table starts empty after a reset, and a frame recorded
 * before the reset would be accepted again. Checkpoints (sender, highest
 * counter) go into core/flash_log.c, two 1 KB pages (see flash_port.h).
 * A checkpoint is written for a new sender and then once per
 * REPLAY_SAVE_STEP counters of that sender, not for every frame, to save
 * flash wear: one page holds 64 checkpoints. */

#include <stdint.h>

#include "replay.h"

typedef enum {
    REPLAY_STORE_OK = 0,
    REPLAY_STORE_ERR_FLASH = -1,     /* mount / write failed */
    REPLAY_STORE_ERR_OVERLAP = -2    /* the firmware reaches into the data pages */
} replay_store_status_t;

/* Call once at boot, AFTER the replay table was initialized: loads the
 * saved checkpoints into it. Returns the number of senders loaded in
 * *loaded (may be NULL). */
int replay_store_load(replay_t *r, uint32_t *loaded);

/* Call from the main loop (not from an interrupt: erasing a page stalls
 * the CPU for ~20 ms). Writes the checkpoints that are due. */
int replay_store_save_due(replay_t *r);

#endif /* REPLAY_STORE_H */
