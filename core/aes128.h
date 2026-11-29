/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#ifndef MESH_AES128_H
#define MESH_AES128_H

/* AES-128 block cipher, encryption direction only (FIPS-197).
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
#define AES128_BLOCK_SIZE  16u
#define AES128_ROUNDS      10u

typedef struct {
    /* 11 round keys of 16 bytes, derived from the key once. */
    uint8_t round_key[(AES128_ROUNDS + 1u) * AES128_BLOCK_SIZE];
} aes128_ctx_t;

/* Expands the key into the round keys. */
void aes128_init(aes128_ctx_t *ctx, const uint8_t key[AES128_KEY_SIZE]);

/* Encrypts one 16-byte block. in and out may be the same buffer. */
void aes128_encrypt_block(const aes128_ctx_t *ctx,
                          const uint8_t in[AES128_BLOCK_SIZE],
                          uint8_t out[AES128_BLOCK_SIZE]);

/* Overwrites the round keys (call when the key is no longer needed). */
void aes128_wipe(aes128_ctx_t *ctx);

#endif /* MESH_AES128_H */
