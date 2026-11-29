/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#include "ccm.h"

#include <string.h>

#define CCM_L          2u        /* bytes for the payload length */
#define B              AES128_BLOCK_SIZE

static int tag_len_ok(size_t tag_len)
{
    return tag_len >= CCM_TAG_MIN && tag_len <= CCM_TAG_MAX && (tag_len % 2u) == 0u;
}

/* Counter block A_i = flags | nonce | i (big-endian, L bytes). */
static void counter_block(uint8_t a[B], const uint8_t nonce[CCM_NONCE_SIZE], uint16_t i)
{
    a[0] = (uint8_t)(CCM_L - 1u);
    memcpy(&a[1], nonce, CCM_NONCE_SIZE);
    a[14] = (uint8_t)(i >> 8);
    a[15] = (uint8_t)i;
}

/* CBC-MAC state: x = AES(x XOR block), one 16-byte block at a time. */
typedef struct {
    const aes128_ctx_t *aes;
    uint8_t x[B];
    uint8_t buf[B];
    size_t  fill;            /* bytes waiting in buf */
} cbc_mac_t;

static void mac_block(cbc_mac_t *m)
{
    for (size_t j = 0; j < B; j++) {
        m->x[j] ^= m->buf[j];
    }
    aes128_encrypt_block(m->aes, m->x, m->x);
    m->fill = 0;
}

static void mac_absorb(cbc_mac_t *m, const uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        m->buf[m->fill++] = data[i];
        if (m->fill == B) {
            mac_block(m);
        }
    }
}

/* Pads the current block with zeros (blocks never span AAD and payload). */
static void mac_pad(cbc_mac_t *m)
{
    if (m->fill > 0u) {
        memset(&m->buf[m->fill], 0, B - m->fill);
        mac_block(m);
    }
}

/* Computes the raw CBC-MAC T (before encryption with S_0). */
static void compute_mac(const aes128_ctx_t *aes, const uint8_t nonce[CCM_NONCE_SIZE],
                        const uint8_t *aad, size_t aad_len,
                        const uint8_t *msg, size_t len, size_t tag_len,
                        uint8_t mac[B])
{
    cbc_mac_t m;
    memset(&m, 0, sizeof(m));
    m.aes = aes;

    /* B_0 = flags | nonce | message length.
     * flags: bit 6 = AAD present, bits 5..3 = (M-2)/2, bits 2..0 = L-1. */
    uint8_t b0[B];
    b0[0] = (uint8_t)((aad_len > 0u ? 0x40u : 0x00u) |
                      (((tag_len - 2u) / 2u) << 3) | (CCM_L - 1u));
    memcpy(&b0[1], nonce, CCM_NONCE_SIZE);
    b0[14] = (uint8_t)(len >> 8);
    b0[15] = (uint8_t)len;
    mac_absorb(&m, b0, B);

    /* AAD, prefixed with its 2-byte length, padded to a block. */
    if (aad_len > 0u) {
        uint8_t alen[2] = { (uint8_t)(aad_len >> 8), (uint8_t)aad_len };
        mac_absorb(&m, alen, sizeof(alen));
        mac_absorb(&m, aad, aad_len);
        mac_pad(&m);
    }
    /* The plaintext, padded to a block. */
    mac_absorb(&m, msg, len);
    mac_pad(&m);

    memcpy(mac, m.x, B);
}

/* XORs data with the key stream AES(A_1), AES(A_2), ... (CTR mode). */
static void ctr_crypt(const aes128_ctx_t *aes, const uint8_t nonce[CCM_NONCE_SIZE],
                      const uint8_t *in, uint8_t *out, size_t len)
{
    uint8_t a[B], s[B];
    uint16_t counter = 1;
    for (size_t off = 0; off < len; off += B, counter++) {
        counter_block(a, nonce, counter);
        aes128_encrypt_block(aes, a, s);
        size_t n = (len - off < B) ? (len - off) : B;
        for (size_t i = 0; i < n; i++) {
            out[off + i] = (uint8_t)(in[off + i] ^ s[i]);
        }
    }
}

/* tag = first tag_len bytes of (T XOR AES(A_0)). */
static void finish_tag(const aes128_ctx_t *aes, const uint8_t nonce[CCM_NONCE_SIZE],
                       const uint8_t mac[B], uint8_t *tag, size_t tag_len)
{
    uint8_t a0[B], s0[B];
    counter_block(a0, nonce, 0);
    aes128_encrypt_block(aes, a0, s0);
    for (size_t i = 0; i < tag_len; i++) {
        tag[i] = (uint8_t)(mac[i] ^ s0[i]);
    }
}

static int args_ok(const aes128_ctx_t *aes, const uint8_t *nonce,
                   const uint8_t *aad, size_t aad_len,
                   const uint8_t *in, const uint8_t *out, size_t len,
                   const uint8_t *tag, size_t tag_len)
{
    return aes != NULL && nonce != NULL && tag != NULL && tag_len_ok(tag_len) &&
           (aad != NULL || aad_len == 0u) && aad_len <= CCM_MAX_AAD &&
           ((in != NULL && out != NULL) || len == 0u) && len <= CCM_MAX_PAYLOAD;
}

int ccm_encrypt(const aes128_ctx_t *aes, const uint8_t nonce[CCM_NONCE_SIZE],
                const uint8_t *aad, size_t aad_len,
                const uint8_t *plaintext, size_t len,
                uint8_t *ciphertext, uint8_t *tag, size_t tag_len)
{
    if (!args_ok(aes, nonce, aad, aad_len, plaintext, ciphertext, len, tag, tag_len)) {
        return CCM_ERR_ARGS;
    }
    uint8_t mac[B];
    /* MAC first: the plaintext buffer may be overwritten by the ciphertext. */
    compute_mac(aes, nonce, aad, aad_len, plaintext, len, tag_len, mac);
    ctr_crypt(aes, nonce, plaintext, ciphertext, len);
    finish_tag(aes, nonce, mac, tag, tag_len);
    return CCM_OK;
}

int ccm_decrypt(const aes128_ctx_t *aes, const uint8_t nonce[CCM_NONCE_SIZE],
                const uint8_t *aad, size_t aad_len,
                const uint8_t *ciphertext, size_t len,
                const uint8_t *tag, size_t tag_len,
                uint8_t *plaintext)
{
    if (!args_ok(aes, nonce, aad, aad_len, ciphertext, plaintext, len, tag, tag_len)) {
        return CCM_ERR_ARGS;
    }
    ctr_crypt(aes, nonce, ciphertext, plaintext, len);

    uint8_t mac[B], expected[CCM_TAG_MAX];
    compute_mac(aes, nonce, aad, aad_len, plaintext, len, tag_len, mac);
    finish_tag(aes, nonce, mac, expected, tag_len);

    /* Compare every byte, so the time does not reveal where they differ. */
    uint8_t diff = 0;
    for (size_t i = 0; i < tag_len; i++) {
        diff |= (uint8_t)(expected[i] ^ tag[i]);
    }
    if (diff != 0u) {
        if (len > 0u) {
            memset(plaintext, 0, len);
        }
        return CCM_ERR_AUTH;
    }
    return CCM_OK;
}
