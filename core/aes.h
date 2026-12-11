/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#ifndef MESH_AES_H
#define MESH_AES_H

/* AES block cipher with 128- or 256-bit keys, encryption direction only
 * (FIPS-197).
 *
 * The mesh uses AES-256 (see secure.h). AES-128 stays supported because
 * the official CCM test vectors (RFC 3610) use it, so the CCM code can
 * still be checked against them.
 *
 * CCM mode (core/ccm.c) needs only the forward cipher, both to encrypt
 * and to decrypt, so the inverse cipher is not implemented.
 *
 * Educational implementation, checked against the FIPS-197 and
 * SP 800-38A test vectors. A product would use a vetted library or the
 * AES hardware of STM32L4/WL. The S-box lookup is not constant-time; on
 * the STM32F103 (no data cache) this does not leak timing through a
 * cache, but it is one more reason to use hardware AES in a product. */

#include <stdint.h>

#define AES128_KEY_SIZE    16u
#define AES256_KEY_SIZE    32u
#define AES_BLOCK_SIZE     16u
#define AES_MAX_ROUNDS     14u     /* AES-128: 10 rounds, AES-256: 14 */

typedef enum {
    AES_OK       =  0,
    AES_ERR_ARGS = -1              /* NULL or a key length other than 16 / 32 */
} aes_status_t;

typedef struct {
    uint8_t rounds;
    /* Up to 15 round keys of 16 bytes, derived from the key once. */
    uint8_t round_key[(AES_MAX_ROUNDS + 1u) * AES_BLOCK_SIZE];
} aes_ctx_t;

/* Expands a 16- or 32-byte key into the round keys. */
int aes_init(aes_ctx_t *ctx, const uint8_t *key, uint32_t key_len);

/* Encrypts one 16-byte block. in and out may be the same buffer. */
void aes_encrypt_block(const aes_ctx_t *ctx,
                       const uint8_t in[AES_BLOCK_SIZE],
                       uint8_t out[AES_BLOCK_SIZE]);

/* Overwrites the round keys (call when the key is no longer needed). */
void aes_wipe(aes_ctx_t *ctx);

#endif /* MESH_AES_H */
