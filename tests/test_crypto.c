/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */

/* Host tests for AES-128 and AES-CCM against official test vectors
 * (FIPS-197, NIST SP 800-38A, RFC 3610) and for tamper detection. */
#include <stdio.h>
#include <string.h>

#include "aes128.h"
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

/* ---------------- AES-128 ---------------- */

static void check_aes(const char *key_hex, const char *pt_hex, const char *ct_hex)
{
    uint8_t key[16], pt[16], ct[16], out[16];
    hex(key_hex, key, sizeof(key));
    hex(pt_hex, pt, sizeof(pt));
    hex(ct_hex, ct, sizeof(ct));

    aes128_ctx_t ctx;
    aes128_init(&ctx, key);
    aes128_encrypt_block(&ctx, pt, out);
    CHECK(memcmp(out, ct, 16) == 0);

    /* In place. */
    aes128_encrypt_block(&ctx, pt, pt);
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
}

static void test_aes_key_expansion(void)
{
    /* FIPS-197 appendix A.1: last round key for 2b7e1516... */
    uint8_t key[16], expect[16];
    hex("2b7e151628aed2a6abf7158809cf4f3c", key, 16);
    hex("d014f9a8c9ee2589e13f0cc8b6630ca6", expect, 16);
    aes128_ctx_t ctx;
    aes128_init(&ctx, key);
    CHECK(memcmp(&ctx.round_key[160], expect, 16) == 0);

    aes128_wipe(&ctx);
    uint8_t zero[sizeof(ctx.round_key)] = { 0 };
    CHECK(memcmp(ctx.round_key, zero, sizeof(zero)) == 0);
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

    aes128_ctx_t aes;
    aes128_init(&aes, key);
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
static void check_ccm(size_t aad_len, const char *pt_hex, size_t tag_len, const char *out_hex)
{
    uint8_t key[16], nonce[13], aad[300], pt[64], expect[96];
    hex("000102030405060708090a0b0c0d0e0f", key, 16);
    hex("101112131415161718191a1b1c", nonce, 13);
    for (size_t i = 0; i < aad_len; i++) {
        aad[i] = (uint8_t)i;
    }
    size_t len = hex(pt_hex, pt, sizeof(pt));
    size_t out_len = hex(out_hex, expect, sizeof(expect));
    CHECK(out_len == len + tag_len);

    aes128_ctx_t aes;
    aes128_init(&aes, key);
    uint8_t ct[64], tag[16];
    CHECK(ccm_encrypt(&aes, nonce, aad_len ? aad : NULL, aad_len, pt, len, ct, tag, tag_len) == CCM_OK);
    CHECK(memcmp(ct, expect, len) == 0);
    CHECK(memcmp(tag, expect + len, tag_len) == 0);

    uint8_t back[64];
    CHECK(ccm_decrypt(&aes, nonce, aad_len ? aad : NULL, aad_len, ct, len, tag, tag_len, back) == CCM_OK);
    CHECK(memcmp(back, pt, len) == 0);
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

/* Shared setup for the tamper tests: a mesh-like header and payload. */
typedef struct {
    aes128_ctx_t aes;
    uint8_t nonce[13];
    uint8_t aad[10];
    uint8_t pt[20];
    uint8_t ct[20];
    uint8_t tag[8];
} sealed_t;

static void seal(sealed_t *s)
{
    uint8_t key[16];
    hex("000102030405060708090a0b0c0d0e0f", key, 16);
    aes128_init(&s->aes, key);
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

    aes128_ctx_t other;
    uint8_t key2[16];
    hex("000102030405060708090a0b0c0d0e0e", key2, 16);   /* one bit different */
    aes128_init(&other, key2);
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
    test_ccm_rfc3610_vector1();
    test_ccm_reference_vectors();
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
