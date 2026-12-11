/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */

/* Host tests for AES-128, AES-256 and AES-CCM against official test vectors
 * (FIPS-197, NIST SP 800-38A, RFC 3610) and for tamper detection. */
#include <stdio.h>
#include <string.h>

#include "aes.h"
#include "ccm.h"

static int failures = 0;

#define CHECK(cond)                                                  \
    do {                                                             \
        if (!(cond)) {                                               \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
            failures++;                                              \
        }                                                            \
    } while (0)

/* Converts a hex string into bytes; returns the number of bytes. */
static size_t hex(const char *s, uint8_t *out, size_t max)
{
    size_t n = 0;
    while (s[0] && s[1] && n < max) {
        unsigned v = 0;
        for (int i = 0; i < 2; i++) {
            char c = s[i];
            v <<= 4;
            v |= (c >= '0' && c <= '9') ? (unsigned)(c - '0')
               : (c >= 'a' && c <= 'f') ? (unsigned)(c - 'a' + 10)
               : (unsigned)(c - 'A' + 10);
        }
        out[n++] = (uint8_t)v;
        s += 2;
    }
    return n;
}

/* ---------------- AES ---------------- */

static void check_aes(const char *key_hex, const char *pt_hex, const char *ct_hex)
{
    uint8_t key[32], pt[16], ct[16], out[16];
    size_t key_len = hex(key_hex, key, sizeof(key));
    hex(pt_hex, pt, sizeof(pt));
    hex(ct_hex, ct, sizeof(ct));

    aes_ctx_t ctx;
    CHECK(aes_init(&ctx, key, (uint32_t)key_len) == AES_OK);
    aes_encrypt_block(&ctx, pt, out);
    CHECK(memcmp(out, ct, 16) == 0);

    /* In place. */
    aes_encrypt_block(&ctx, pt, pt);
    CHECK(memcmp(pt, ct, 16) == 0);
}

static void test_aes_vectors(void)
{
    /* FIPS-197 appendix C.1 */
    check_aes("000102030405060708090a0b0c0d0e0f",
              "00112233445566778899aabbccddeeff",
              "69c4e0d86a7b0430d8cdb78070b4c55a");
    /* FIPS-197 appendix B */
    check_aes("2b7e151628aed2a6abf7158809cf4f3c",
              "3243f6a8885a308d313198a2e0370734",
              "3925841d02dc09fbdc118597196a0b32");
    /* NIST SP 800-38A F.1.1, ECB-AES128 block 1 */
    check_aes("2b7e151628aed2a6abf7158809cf4f3c",
              "6bc1bee22e409f96e93d7e117393172a",
              "3ad77bb40d7a3660a89ecaf32466ef97");
    /* FIPS-197 appendix C.3: AES-256 */
    check_aes("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f",
              "00112233445566778899aabbccddeeff",
              "8ea2b7ca516745bfeafc49904b496089");
    /* NIST SP 800-38A F.1.5, ECB-AES256 block 1 */
    check_aes("603deb1015ca71be2b73aef0857d77811f352c073b6108d72d9810a30914dff4",
              "6bc1bee22e409f96e93d7e117393172a",
              "f3eed1bdb5d2a03c064b5a7e3db181f8");
}

static void test_aes_key_expansion(void)
{
    /* FIPS-197 appendix A.1: last round key for 2b7e1516... */
    uint8_t key[16], expect[16];
    hex("2b7e151628aed2a6abf7158809cf4f3c", key, 16);
    hex("d014f9a8c9ee2589e13f0cc8b6630ca6", expect, 16);
    aes_ctx_t ctx;
    CHECK(aes_init(&ctx, key, AES128_KEY_SIZE) == AES_OK);
    CHECK(ctx.rounds == 10u);
    CHECK(memcmp(&ctx.round_key[160], expect, 16) == 0);

    aes_wipe(&ctx);
    uint8_t zero[sizeof(ctx.round_key)] = { 0 };
    CHECK(memcmp(ctx.round_key, zero, sizeof(zero)) == 0);
    CHECK(ctx.rounds == 0u);
}

static void test_aes256_key_expansion(void)
{
    /* FIPS-197 appendix A.3: last round key (w[56..59]) for 603deb10... */
    uint8_t key[32], expect[16];
    hex("603deb1015ca71be2b73aef0857d77811f352c073b6108d72d9810a30914dff4", key, 32);
    hex("fe4890d1e6188d0b046df344706c631e", expect, 16);
    aes_ctx_t ctx;
    CHECK(aes_init(&ctx, key, AES256_KEY_SIZE) == AES_OK);
    CHECK(ctx.rounds == 14u);
    CHECK(memcmp(&ctx.round_key[224], expect, 16) == 0);
}

static void test_aes_bad_args(void)
{
    uint8_t key[32] = { 0 };
    aes_ctx_t ctx;
    CHECK(aes_init(&ctx, key, 24u) == AES_ERR_ARGS);   /* AES-192 not supported */
    CHECK(aes_init(&ctx, key, 0u) == AES_ERR_ARGS);
    CHECK(aes_init(NULL, key, 32u) == AES_ERR_ARGS);
    CHECK(aes_init(&ctx, NULL, 32u) == AES_ERR_ARGS);
}

/* ---------------- AES-CCM ---------------- */

static void test_ccm_rfc3610_vector1(void)
{
    /* RFC 3610, packet vector #1: 8-byte header, 23-byte payload, M = 8. */
    uint8_t key[16], nonce[13], aad[8], pt[23], expect[31];
    hex("c0c1c2c3c4c5c6c7c8c9cacbcccdcecf", key, 16);
    hex("00000003020100a0a1a2a3a4a5", nonce, 13);
    hex("0001020304050607", aad, 8);
    hex("08090a0b0c0d0e0f101112131415161718191a1b1c1d1e", pt, 23);
    hex("588c979a61c663d2f066d0c2c0f989806d5f6b61dac384"
        "17e8d12cfdf926e0", expect, 31);

    aes_ctx_t aes;
    CHECK(aes_init(&aes, key, AES128_KEY_SIZE) == AES_OK);
    uint8_t ct[23], tag[8];
    CHECK(ccm_encrypt(&aes, nonce, aad, 8, pt, 23, ct, tag, 8) == CCM_OK);
    CHECK(memcmp(ct, expect, 23) == 0);
    CHECK(memcmp(tag, expect + 23, 8) == 0);

    uint8_t back[23];
    CHECK(ccm_decrypt(&aes, nonce, aad, 8, ct, 23, tag, 8, back) == CCM_OK);
    CHECK(memcmp(back, pt, 23) == 0);
}

/* Cross-checked with Python "cryptography" AESCCM (key 00..0f,
 * nonce 10..1c): different header / payload / tag sizes. */
static void check_ccm_key(const char *key_hex, size_t aad_len, const char *pt_hex,
                          size_t tag_len, const char *out_hex)
{
    uint8_t key[32], nonce[13], aad[300], pt[64], expect[96];
    size_t key_len = hex(key_hex, key, sizeof(key));
    hex("101112131415161718191a1b1c", nonce, 13);
    for (size_t i = 0; i < aad_len; i++) {
        aad[i] = (uint8_t)i;
    }
    size_t len = hex(pt_hex, pt, sizeof(pt));
    size_t out_len = hex(out_hex, expect, sizeof(expect));
    CHECK(out_len == len + tag_len);

    aes_ctx_t aes;
    CHECK(aes_init(&aes, key, (uint32_t)key_len) == AES_OK);
    uint8_t ct[64], tag[16];
    CHECK(ccm_encrypt(&aes, nonce, aad_len ? aad : NULL, aad_len, pt, len, ct, tag, tag_len) == CCM_OK);
    CHECK(memcmp(ct, expect, len) == 0);
    CHECK(memcmp(tag, expect + len, tag_len) == 0);

    uint8_t back[64];
    CHECK(ccm_decrypt(&aes, nonce, aad_len ? aad : NULL, aad_len, ct, len, tag, tag_len, back) == CCM_OK);
    CHECK(memcmp(back, pt, len) == 0);
}

static void check_ccm(size_t aad_len, const char *pt_hex, size_t tag_len, const char *out_hex)
{
    check_ccm_key("000102030405060708090a0b0c0d0e0f", aad_len, pt_hex, tag_len, out_hex);
}

static void test_ccm_reference_vectors(void)
{
    /* No header, "hello mesh", 8-byte tag. */
    check_ccm(0, "68656c6c6f206d657368", 8, "14841c2dd77c83b1c831468727c41b89316a");
    /* Header only, no payload, 4-byte tag (authentication without secrecy). */
    check_ccm(10, "", 4, "dccc243e");
    /* 40-byte payload (3 blocks, last one partial), 16-byte tag. */
    check_ccm(10, "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f2021222324252627",
              16, "7ce07242bc59e8d3b350429a230a628e3ac2476a6b82883d255400c892a59b5c"
                  "255bbdfd05b582bd4208ae76a97ea86af1704fca37842afe");
    /* Long header (300 bytes, many blocks), "msg 5". */
    check_ccm(300, "6d73672035", 8, "119217618d372c5a3d33760227");
}

/* AES-256-CCM, as used by the mesh. Cross-checked with Python
 * "cryptography" AESCCM (key 00..1f, nonce 10..1c). */
static void test_ccm_aes256_vectors(void)
{
    const char *key256 = "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f";
    check_ccm_key(key256, 0, "68656c6c6f206d657368", 8, "75d72084b88f1b1d144878ccc5a4049d4e1c");
    check_ccm_key(key256, 10,
                  "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f2021222324252627",
                  16, "1db34eebd3aa707f6f299d97a23b7e47520da63f38c4e0ffc7de4123cb12581e"
                      "5ea819a42adf558d814f9604d2c9ba17f396a09840c69bd9");
}

/* Shared setup for the tamper tests: a mesh-like header and payload. */
typedef struct {
    aes_ctx_t aes;
    uint8_t nonce[13];
    uint8_t aad[10];
    uint8_t pt[20];
    uint8_t ct[20];
    uint8_t tag[8];
} sealed_t;

static void seal(sealed_t *s)
{
    uint8_t key[32];
    hex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", key, 32);
    CHECK(aes_init(&s->aes, key, AES256_KEY_SIZE) == AES_OK);
    hex("4501000093450000000000aa00", s->nonce, 13);
    hex("02450fffff9345000000", s->aad, 10);
    memcpy(s->pt, "msg 5 from node 4501", 20);
    CHECK(ccm_encrypt(&s->aes, s->nonce, s->aad, 10, s->pt, 20, s->ct, s->tag, 8) == CCM_OK);
    CHECK(memcmp(s->ct, s->pt, 20) != 0);            /* really encrypted */
}

static void test_ccm_detects_any_change(void)
{
    sealed_t s;
    seal(&s);
    uint8_t out[20];

    /* Every single bit flip in payload, header or tag is caught. */
    int caught = 0, total = 0;
    for (int part = 0; part < 3; part++) {
        uint8_t *buf = (part == 0) ? s.ct : (part == 1) ? s.aad : s.tag;
        size_t n = (part == 0) ? 20 : (part == 1) ? 10 : 8;
        for (size_t i = 0; i < n; i++) {
            for (int bit = 0; bit < 8; bit++) {
                buf[i] ^= (uint8_t)(1u << bit);
                memset(out, 0x55, sizeof(out));
                int rc = ccm_decrypt(&s.aes, s.nonce, s.aad, 10, s.ct, 20, s.tag, 8, out);
                total++;
                if (rc == CCM_ERR_AUTH) {
                    uint8_t zero[20] = { 0 };
                    caught += (memcmp(out, zero, 20) == 0);   /* output wiped */
                }
                buf[i] ^= (uint8_t)(1u << bit);
            }
        }
    }
    CHECK(caught == total);
    CHECK(ccm_decrypt(&s.aes, s.nonce, s.aad, 10, s.ct, 20, s.tag, 8, out) == CCM_OK);
}

static void test_ccm_wrong_key_and_nonce(void)
{
    sealed_t s;
    seal(&s);
    uint8_t out[20];

    aes_ctx_t other;
    uint8_t key2[32];
    hex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1e", key2, 32); /* one bit different */
    CHECK(aes_init(&other, key2, AES256_KEY_SIZE) == AES_OK);
    CHECK(ccm_decrypt(&other, s.nonce, s.aad, 10, s.ct, 20, s.tag, 8, out) == CCM_ERR_AUTH);

    s.nonce[12] ^= 1u;                                   /* different counter */
    CHECK(ccm_decrypt(&s.aes, s.nonce, s.aad, 10, s.ct, 20, s.tag, 8, out) == CCM_ERR_AUTH);
}

static void test_ccm_same_text_different_nonce(void)
{
    /* The same message under two nonces looks completely different. */
    sealed_t a, b;
    seal(&a);
    seal(&b);
    b.nonce[12] ^= 1u;
    CHECK(ccm_encrypt(&b.aes, b.nonce, b.aad, 10, b.pt, 20, b.ct, b.tag, 8) == CCM_OK);
    CHECK(memcmp(a.ct, b.ct, 20) != 0);
    CHECK(memcmp(a.tag, b.tag, 8) != 0);
}

static void test_ccm_in_place_and_args(void)
{
    sealed_t s;
    seal(&s);
    uint8_t buf[20];
    memcpy(buf, s.pt, 20);
    uint8_t tag[8];
    CHECK(ccm_encrypt(&s.aes, s.nonce, s.aad, 10, buf, 20, buf, tag, 8) == CCM_OK);
    CHECK(memcmp(buf, s.ct, 20) == 0 && memcmp(tag, s.tag, 8) == 0);
    CHECK(ccm_decrypt(&s.aes, s.nonce, s.aad, 10, buf, 20, tag, 8, buf) == CCM_OK);
    CHECK(memcmp(buf, s.pt, 20) == 0);

    uint8_t out[20];
    CHECK(ccm_encrypt(&s.aes, s.nonce, s.aad, 10, s.pt, 20, out, tag, 5) == CCM_ERR_ARGS);   /* odd */
    CHECK(ccm_encrypt(&s.aes, s.nonce, s.aad, 10, s.pt, 20, out, tag, 2) == CCM_ERR_ARGS);   /* short */
    CHECK(ccm_encrypt(&s.aes, s.nonce, s.aad, 10, s.pt, 20, out, tag, 18) == CCM_ERR_ARGS);  /* long */
    CHECK(ccm_encrypt(NULL, s.nonce, s.aad, 10, s.pt, 20, out, tag, 8) == CCM_ERR_ARGS);
    CHECK(ccm_encrypt(&s.aes, s.nonce, NULL, 10, s.pt, 20, out, tag, 8) == CCM_ERR_ARGS);
    CHECK(ccm_decrypt(&s.aes, s.nonce, s.aad, 10, s.ct, 20, NULL, 8, out) == CCM_ERR_ARGS);
}

int main(void)
{
    test_aes_vectors();
    test_aes_key_expansion();
    test_aes256_key_expansion();
    test_aes_bad_args();
    test_ccm_rfc3610_vector1();
    test_ccm_reference_vectors();
    test_ccm_aes256_vectors();
    test_ccm_detects_any_change();
    test_ccm_wrong_key_and_nonce();
    test_ccm_same_text_different_nonce();
    test_ccm_in_place_and_args();

    if (failures == 0) {
        printf("test_crypto: all tests passed\n");
        return 0;
    }
    printf("test_crypto: %d failure(s)\n", failures);
    return 1;
}
