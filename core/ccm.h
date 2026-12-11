/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#ifndef MESH_CCM_H
#define MESH_CCM_H

/* AES-CCM authenticated encryption (NIST SP 800-38C, RFC 3610), with an
 * AES-128 or AES-256 key (the mesh uses AES-256).
 *
 * One call does two things:
 *   - encrypts the payload (CTR mode: AES of a counter, XORed in);
 *   - computes a tag (CBC-MAC) over the header AND the payload, so any
 *     change to either is detected, and nobody without the key can make
 *     a valid packet.
 *
 * Parameters used here: 13-byte nonce (L = 2, payload up to 65535 bytes),
 * tag of 4..16 bytes (even). The nonce must NEVER repeat with the same
 * key: in the mesh it is built from the sender address and a counter. */

#include <stddef.h>
#include <stdint.h>

#include "aes.h"

#define CCM_NONCE_SIZE    13u
#define CCM_TAG_MIN       4u
#define CCM_TAG_MAX       16u
#define CCM_MAX_AAD       0xFEFFu     /* 2-byte length encoding */
#define CCM_MAX_PAYLOAD   0xFFFFu     /* L = 2 */

typedef enum {
    CCM_OK          =  0,
    CCM_ERR_ARGS    = -1,   /* NULL, bad tag length, too long */
    CCM_ERR_AUTH    = -2    /* tag mismatch: wrong key or tampered data */
} ccm_status_t;

/* Encrypts len bytes of plaintext into ciphertext (may be the same buffer)
 * and writes tag_len bytes of tag. aad = data that is authenticated but
 * sent in clear (our packet header). */
int ccm_encrypt(const aes_ctx_t *aes, const uint8_t nonce[CCM_NONCE_SIZE],
                const uint8_t *aad, size_t aad_len,
                const uint8_t *plaintext, size_t len,
                uint8_t *ciphertext, uint8_t *tag, size_t tag_len);

/* Checks the tag and decrypts. On CCM_ERR_AUTH the output is zeroed, so
 * forged data is never used by mistake. */
int ccm_decrypt(const aes_ctx_t *aes, const uint8_t nonce[CCM_NONCE_SIZE],
                const uint8_t *aad, size_t aad_len,
                const uint8_t *ciphertext, size_t len,
                const uint8_t *tag, size_t tag_len,
                uint8_t *plaintext);

#endif /* MESH_CCM_H */
