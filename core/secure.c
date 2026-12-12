/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#include "secure.h"

#include <stddef.h>
#include <string.h>

#include "ccm.h"

#define AAD_SIZE 9u

void secure_init(secure_ctx_t *s, const uint8_t key[SECURE_KEY_SIZE],
                 uint32_t first_counter, uint32_t last_counter)
{
    if (s == NULL || key == NULL) {
        return;
    }
    if (aes_init(&s->aes, key, SECURE_KEY_SIZE) != AES_OK) {
        return;
    }
    secure_set_range(s, first_counter, last_counter);
}

void secure_set_node_id(secure_ctx_t *s, uint32_t node_id)
{
    if (s != NULL) {
        s->node_id = node_id;
    }
}

uint32_t secure_node_id_from_uid(uint32_t w0, uint32_t w1, uint32_t w2)
{
    /* murmur3-style finalizer over all 96 bits. */
    uint32_t h = (w0 * 0xCC9E2D51u) ^ (w1 * 0x1B873593u) ^ (w2 * 0xE6546B64u);
    h ^= h >> 16;
    h *= 0x85EBCA6Bu;
    h ^= h >> 13;
    h *= 0xC2B2AE35u;
    h ^= h >> 16;
    return h;
}

static void put_u32_le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get_u32_le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

void secure_set_range(secure_ctx_t *s, uint32_t first_counter, uint32_t last_counter)
{
    if (s != NULL) {
        s->next_counter = first_counter;
        s->last_counter = last_counter;
    }
}

uint32_t secure_remaining(const secure_ctx_t *s)
{
    if (s == NULL || s->next_counter > s->last_counter) {
        return 0;
    }
    uint32_t left = s->last_counter - s->next_counter;
    return (left == UINT32_MAX) ? UINT32_MAX : left + 1u;
}

/* Header fields protected by the tag (everything except ttl). */
static void make_aad(const mesh_packet_t *pkt, uint8_t aad[AAD_SIZE])
{
    aad[0] = pkt->version;
    aad[1] = pkt->type;
    aad[2] = (uint8_t)pkt->src;
    aad[3] = (uint8_t)(pkt->src >> 8);
    aad[4] = (uint8_t)pkt->dst;
    aad[5] = (uint8_t)(pkt->dst >> 8);
    aad[6] = (uint8_t)pkt->msg_id;
    aad[7] = (uint8_t)(pkt->msg_id >> 8);
    aad[8] = pkt->len;
}

static void make_nonce(uint16_t src, uint32_t counter, uint32_t node_id,
                       uint8_t nonce[CCM_NONCE_SIZE])
{
    memset(nonce, 0, CCM_NONCE_SIZE);
    nonce[0] = (uint8_t)(src >> 8);
    nonce[1] = (uint8_t)src;
    nonce[2] = (uint8_t)(counter >> 24);
    nonce[3] = (uint8_t)(counter >> 16);
    nonce[4] = (uint8_t)(counter >> 8);
    nonce[5] = (uint8_t)counter;
    nonce[6] = (uint8_t)(node_id >> 24);
    nonce[7] = (uint8_t)(node_id >> 16);
    nonce[8] = (uint8_t)(node_id >> 8);
    nonce[9] = (uint8_t)node_id;
}

int secure_seal(secure_ctx_t *s, mesh_packet_t *pkt, const uint8_t *text, uint8_t text_len)
{
    if (s == NULL || pkt == NULL || (text == NULL && text_len > 0u) ||
        text_len > SECURE_MAX_TEXT || pkt->type != MESH_TYPE_SECURE_DATA) {
        return SECURE_ERR_ARGS;
    }
    if (secure_remaining(s) == 0u) {
        return SECURE_ERR_EXHAUSTED;     /* never reuse a nonce */
    }
    uint32_t counter = s->next_counter++;

    pkt->len = (uint8_t)(SECURE_OVERHEAD + text_len);
    put_u32_le(&pkt->payload[0], counter);
    put_u32_le(&pkt->payload[SECURE_COUNTER_SIZE], s->node_id);

    uint8_t aad[AAD_SIZE], nonce[CCM_NONCE_SIZE];
    make_aad(pkt, aad);
    make_nonce(pkt->src, counter, s->node_id, nonce);

    uint8_t *ct = &pkt->payload[SECURE_HEADER_SIZE];
    uint8_t *tag = ct + text_len;
    int rc = ccm_encrypt(&s->aes, nonce, aad, sizeof(aad), text, text_len, ct, tag, SECURE_TAG_SIZE);
    return (rc == CCM_OK) ? SECURE_OK : SECURE_ERR_ARGS;
}

int secure_open(const secure_ctx_t *s, const mesh_packet_t *pkt,
                uint8_t *text, uint8_t *text_len, uint32_t *counter)
{
    if (s == NULL || pkt == NULL || text == NULL || text_len == NULL || counter == NULL ||
        pkt->type != MESH_TYPE_SECURE_DATA) {
        return SECURE_ERR_ARGS;
    }
    if (pkt->len < SECURE_OVERHEAD) {
        return SECURE_ERR_FORMAT;
    }
    uint32_t c = get_u32_le(&pkt->payload[0]);
    uint32_t node_id = get_u32_le(&pkt->payload[SECURE_COUNTER_SIZE]);
    uint8_t len = (uint8_t)(pkt->len - SECURE_OVERHEAD);

    uint8_t aad[AAD_SIZE], nonce[CCM_NONCE_SIZE];
    make_aad(pkt, aad);
    make_nonce(pkt->src, c, node_id, nonce);

    const uint8_t *ct = &pkt->payload[SECURE_HEADER_SIZE];
    int rc = ccm_decrypt(&s->aes, nonce, aad, sizeof(aad), ct, len,
                         ct + len, SECURE_TAG_SIZE, text);
    if (rc != CCM_OK) {
        *text_len = 0;
        return SECURE_ERR_AUTH;
    }
    *text_len = len;
    *counter = c;
    return SECURE_OK;
}
