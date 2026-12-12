/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#ifndef MESH_NEIGHBOR_H
#define MESH_NEIGHBOR_H

/* Neighbor table: which nodes this node hears directly (one hop).
 *
 * Every node broadcasts a HELLO frame from time to time with ttl = 1, so it
 * is never forwarded: whoever receives a HELLO hears its sender directly.
 * For each neighbor we keep the signal of the last HELLO (RSSI/SNR), when
 * it was heard, and how many HELLOs were heard and missed. HELLOs carry a
 * sequence number (msg_id), so a gap in the numbers means lost HELLOs,
 * which gives the link quality in each direction without extra traffic.
 *
 * A neighbor that stays silent for timeout_ms is removed. The table has a
 * fixed size; when it is full, the neighbor heard longest ago is replaced,
 * but only if it has been silent for more than half the timeout. HELLOs
 * are not authenticated: without this rule, HELLOs from made-up addresses
 * could push every real neighbor out of the table.
 * No dynamic memory, pure C, so it runs on STM32 and in PC tests. */

#include <stdint.h>

#define NEIGHBOR_MAX          8u     /* neighbors remembered */
#define NEIGHBOR_MAX_SEQ_GAP  16u    /* bigger jump = sender rebooted, not losses */
#define NEIGHBOR_RSSI_UNKNOWN INT16_MIN

typedef struct {
    uint8_t  used;
    uint16_t addr;
    int16_t  rssi_dbm;       /* of the last HELLO, or NEIGHBOR_RSSI_UNKNOWN */
    int8_t   snr_db;
    uint16_t last_seq;       /* msg_id of the last HELLO */
    uint32_t first_seen_ms;
    uint32_t last_seen_ms;
    uint32_t heard;          /* HELLOs received */
    uint32_t missed;         /* HELLOs lost (gaps in the sequence numbers) */
} neighbor_t;

typedef struct {
    neighbor_t entry[NEIGHBOR_MAX];
    uint32_t   timeout_ms;
} neighbor_table_t;

typedef enum {
    NEIGHBOR_NEW = 0,        /* first HELLO from this node (or after expiry) */
    NEIGHBOR_UPDATED,        /* known neighbor, entry refreshed */
    NEIGHBOR_REPEATED,       /* same sequence number again: signal refreshed, not counted */
    NEIGHBOR_ERR_ARGS,       /* NULL table, address 0 or broadcast */
    NEIGHBOR_TABLE_FULL      /* new node not stored: every entry was heard recently */
} neighbor_result_t;

void neighbor_init(neighbor_table_t *t, uint32_t timeout_ms);

/* Records a HELLO from addr with sequence number seq, heard at now_ms. */
neighbor_result_t neighbor_on_hello(neighbor_table_t *t, uint16_t addr, uint16_t seq,
                                    int16_t rssi_dbm, int8_t snr_db, uint32_t now_ms);

/* Removes neighbors not heard for longer than timeout_ms.
 * Returns how many were removed. */
uint32_t neighbor_expire(neighbor_table_t *t, uint32_t now_ms);

uint32_t neighbor_count(const neighbor_table_t *t);

/* The entry for addr, or NULL. */
const neighbor_t *neighbor_find(const neighbor_table_t *t, uint16_t addr);

/* The i-th slot (0..NEIGHBOR_MAX-1) if it is in use, otherwise NULL.
 * For printing the table: for (i = 0; i < NEIGHBOR_MAX; i++) ... */
const neighbor_t *neighbor_at(const neighbor_table_t *t, uint32_t i);

/* Share of HELLOs received, 0..100 %. 100 when nothing was missed yet. */
uint8_t neighbor_link_percent(const neighbor_t *n);

#endif /* MESH_NEIGHBOR_H */
