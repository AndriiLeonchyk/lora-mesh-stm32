/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#ifndef MESH_SECURE_H
#define MESH_SECURE_H

/* Encrypted mesh payload (frame type MESH_TYPE_SECURE_DATA, protocol v4).
 *
 * Payload layout:
 *     | counter (4 B, LE, clear) | node id (4 B, LE, clear) | ciphertext | tag (8 B) |
 *
 * - AES-256-CCM with the pre-shared 32-byte network key (since v3;
 *   v2 used AES-128).
 * - Nonce (13 B) = src (2 B) | counter (4 B) | node id (4 B) | 3 zero bytes.
 *   The counter never repeats for one sender. The node id (a hash of the
 *   96-bit chip UID, added in v4) keeps the nonces of two nodes apart even
 *   if their 16-bit addresses collide: every node's boot counter starts at
 *   1, so src + counter alone could repeat on two boards.
 * - Authenticated but not encrypted (AAD): version, type, src, dst,
 *   msg_id and len. TTL is left out because every hop decrements it.
 * - Relays forward the frame unchanged except for the TTL (and the frame
 *   CRC, which is recomputed); the tag stays valid. */

#include <stdint.h>

#include "aes.h"
#include "packet.h"

#define SECURE_COUNTER_SIZE  4u
#define SECURE_TAG_SIZE      8u
#define SECURE_NODE_ID_SIZE  4u
#define SECURE_HEADER_SIZE   (SECURE_COUNTER_SIZE + SECURE_NODE_ID_SIZE)
#define SECURE_OVERHEAD      (SECURE_HEADER_SIZE + SECURE_TAG_SIZE)
#define SECURE_MAX_TEXT      (MESH_MAX_PAYLOAD - SECURE_OVERHEAD)
#define SECURE_KEY_SIZE      AES256_KEY_SIZE

typedef enum {
    SECURE_OK            =  0,
    SECURE_ERR_ARGS      = -1,   /* NULL, text too long, wrong frame type */
    SECURE_ERR_EXHAUSTED = -2,   /* no unused counter left in this range */
    SECURE_ERR_AUTH      = -3,   /* tag mismatch: forged, changed or wrong key */
    SECURE_ERR_FORMAT    = -4    /* payload shorter than counter + tag */
} secure_status_t;

typedef struct {
    aes_ctx_t    aes;
    uint32_t     next_counter;   /* counter for the next frame we seal */
    uint32_t     last_counter;   /* last counter allowed in this range */
    uint32_t     node_id;        /* our node id, goes into every nonce we seal */
} secure_ctx_t;

/* Sets the key and the counter range [first, last] this node may use.
 * On STM32 the range comes from a boot counter kept in flash, so it is
 * different after every reboot. */
void secure_init(secure_ctx_t *s, const uint8_t key[SECURE_KEY_SIZE],
                 uint32_t first_counter, uint32_t last_counter);

/* Sets our node id (see secure_node_id_from_uid). 0 until set. */
void secure_set_node_id(secure_ctx_t *s, uint32_t node_id);

/* A 32-bit node id from the 96-bit chip unique ID. It is mixed with other
 * constants than the 16-bit address, so a collision of the addresses does
 * not mean a collision of the ids. */
uint32_t secure_node_id_from_uid(uint32_t w0, uint32_t w1, uint32_t w2);

/* Gives a new counter range (when the old one is used up). */
void secure_set_range(secure_ctx_t *s, uint32_t first_counter, uint32_t last_counter);

/* Counters still available in the current range. */
uint32_t secure_remaining(const secure_ctx_t *s);

/* Encrypts text into pkt->payload and sets pkt->len. The header fields
 * (version, type = SECURE_DATA, src, dst, msg_id) must already be set,
 * because they are authenticated. Uses one counter. */
int secure_seal(secure_ctx_t *s, mesh_packet_t *pkt, const uint8_t *text, uint8_t text_len);

/* Verifies and decrypts a received SECURE_DATA packet into text
 * (SECURE_MAX_TEXT bytes). On success also returns the sender's counter
 * for the replay check. */
int secure_open(const secure_ctx_t *s, const mesh_packet_t *pkt,
                uint8_t *text, uint8_t *text_len, uint32_t *counter);

#endif /* MESH_SECURE_H */
