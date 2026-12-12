/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */

/* Host tests for the encrypted mesh payload, replay protection and the
 * secure mesh node: a node without the key, forged and tampered frames,
 * recorded frames sent again, and a plaintext downgrade attempt. */
#include <stdio.h>
#include <string.h>

#include "mesh_app.h"
#include "replay.h"
#include "secure.h"

static int failures = 0;

#define CHECK(cond)                                                  \
    do {                                                             \
        if (!(cond)) {                                               \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
            failures++;                                              \
        }                                                            \
    } while (0)

/* AES-256 network keys (32 bytes); OTHER differs in the last bit only. */
static const uint8_t KEY[SECURE_KEY_SIZE] = {
    0x10, 0x21, 0x32, 0x43, 0x54, 0x65, 0x76, 0x87, 0x98, 0xA9, 0xBA, 0xCB, 0xDC, 0xED, 0xFE, 0x0F,
    0x0F, 0x1E, 0x2D, 0x3C, 0x4B, 0x5A, 0x69, 0x78, 0x87, 0x96, 0xA5, 0xB4, 0xC3, 0xD2, 0xE1, 0xF0 };
static const uint8_t OTHER[SECURE_KEY_SIZE] = {
    0x10, 0x21, 0x32, 0x43, 0x54, 0x65, 0x76, 0x87, 0x98, 0xA9, 0xBA, 0xCB, 0xDC, 0xED, 0xFE, 0x0F,
    0x0F, 0x1E, 0x2D, 0x3C, 0x4B, 0x5A, 0x69, 0x78, 0x87, 0x96, 0xA5, 0xB4, 0xC3, 0xD2, 0xE1, 0xF1 };

/* 1 if needle occurs in buf (memmem is not standard C). */
static int contains(const uint8_t *buf, size_t len, const char *needle)
{
    size_t n = strlen(needle);
    for (size_t i = 0; i + n <= len; i++) {
        if (memcmp(buf + i, needle, n) == 0) {
            return 1;
        }
    }
    return 0;
}

/* ---------------- Replay window ---------------- */

static void test_replay_window(void)
{
    replay_t r;
    replay_init(&r);
    CHECK(replay_check(&r, 0x0A, 100) == REPLAY_ACCEPT);
    CHECK(replay_check(&r, 0x0A, 100) == REPLAY_DUPLICATE);
    CHECK(replay_check(&r, 0x0A, 101) == REPLAY_ACCEPT);
    CHECK(replay_check(&r, 0x0A, 105) == REPLAY_ACCEPT);
    /* Late but never seen: accepted once (another path through the mesh). */
    CHECK(replay_check(&r, 0x0A, 103) == REPLAY_ACCEPT);
    CHECK(replay_check(&r, 0x0A, 103) == REPLAY_DUPLICATE);
    /* Far ahead: the window jumps. */
    CHECK(replay_check(&r, 0x0A, 1000) == REPLAY_ACCEPT);
    CHECK(replay_check(&r, 0x0A, 1000 - REPLAY_WINDOW + 1) == REPLAY_ACCEPT);
    CHECK(replay_check(&r, 0x0A, 1000 - REPLAY_WINDOW) == REPLAY_TOO_OLD);
    CHECK(replay_check(&r, 0x0A, 105) == REPLAY_TOO_OLD);
    /* Senders are independent. */
    CHECK(replay_check(&r, 0x0B, 100) == REPLAY_ACCEPT);
}

static void test_replay_eviction(void)
{
    replay_t r;
    replay_init(&r);
    for (uint16_t src = 1; src <= REPLAY_MAX_SENDERS; src++) {
        CHECK(replay_check(&r, src, 50) == REPLAY_ACCEPT);
    }
    /* Sender 1 is used again, so sender 2 is now the least recently used. */
    CHECK(replay_check(&r, 1, 51) == REPLAY_ACCEPT);
    CHECK(replay_check(&r, 0x99, 7) == REPLAY_ACCEPT);       /* evicts sender 2 */
    CHECK(replay_check(&r, 1, 51) == REPLAY_DUPLICATE);      /* sender 1 kept */
    /* Documented limitation: an evicted sender starts over. */
    CHECK(replay_check(&r, 2, 50) == REPLAY_ACCEPT);
}

/* ---------------- Seal / open ---------------- */

static mesh_packet_t make_header(uint16_t src, uint16_t msg_id)
{
    mesh_packet_t p;
    memset(&p, 0, sizeof(p));
    p.version = MESH_PROTOCOL_VERSION;
    p.type = MESH_TYPE_SECURE_DATA;
    p.src = src;
    p.dst = MESH_ADDR_BROADCAST;
    p.msg_id = msg_id;
    p.ttl = 3;
    return p;
}

/* Writes every due checkpoint into a fake "flash" table (src -> highest),
 * as the STM32 port does after each received frame. */
#define FAKE_FLASH_MAX 16u
typedef struct {
    replay_checkpoint_t cp[FAKE_FLASH_MAX];
    uint32_t n;
    uint32_t writes;
} fake_store_t;

static void store_due(replay_t *r, fake_store_t *f)
{
    replay_checkpoint_t due[REPLAY_MAX_SENDERS];
    uint32_t n = replay_due(r, due, REPLAY_MAX_SENDERS);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t j = 0;
        while (j < f->n && f->cp[j].src != due[i].src) {
            j++;
        }
        if (j == f->n && f->n < FAKE_FLASH_MAX) {
            f->n++;
        }
        f->cp[j] = due[i];
        f->writes++;
        replay_mark_saved(r, due[i].src, due[i].highest);
    }
}

static void test_replay_checkpoint_schedule(void)
{
    replay_t r;
    replay_checkpoint_t due[REPLAY_MAX_SENDERS];
    replay_init(&r);

    CHECK(replay_due(&r, due, REPLAY_MAX_SENDERS) == 0u);
    CHECK(replay_check(&r, 0x0A, 100) == REPLAY_ACCEPT);
    /* A new sender is saved at once. */
    CHECK(replay_due(&r, due, REPLAY_MAX_SENDERS) == 1u);
    CHECK(due[0].src == 0x0A && due[0].highest == 100u);
    replay_mark_saved(&r, 0x0A, 100);
    CHECK(replay_due(&r, due, REPLAY_MAX_SENDERS) == 0u);

    /* Then only every REPLAY_SAVE_STEP counters (fewer flash writes). */
    for (uint32_t c = 101; c < 100u + REPLAY_SAVE_STEP; c++) {
        CHECK(replay_check(&r, 0x0A, c) == REPLAY_ACCEPT);
        CHECK(replay_due(&r, due, REPLAY_MAX_SENDERS) == 0u);
    }
    CHECK(replay_check(&r, 0x0A, 100u + REPLAY_SAVE_STEP) == REPLAY_ACCEPT);
    CHECK(replay_due(&r, due, REPLAY_MAX_SENDERS) == 1u);
    CHECK(replay_all(&r, due, REPLAY_MAX_SENDERS) == 1u);
}

/* The case from the code review: the receiver reboots, its RAM table is
 * empty, and an attacker plays frames recorded before the reboot. */
static void test_replay_survives_receiver_reboot(void)
{
    fake_store_t flash;
    memset(&flash, 0, sizeof(flash));
    replay_t before;
    replay_init(&before);
    for (uint32_t c = 1000; c <= 1050u; c++) {
        CHECK(replay_check(&before, 0x0A, c) == REPLAY_ACCEPT);
        store_due(&before, &flash);
    }
    CHECK(replay_check(&before, 0x0B, 7) == REPLAY_ACCEPT);
    store_due(&before, &flash);
    /* 52 frames, but only a few flash writes. */
    CHECK(flash.writes <= 2u + 51u / REPLAY_SAVE_STEP + 1u);

    /* Reboot: an empty table would accept everything again. */
    replay_t empty;
    replay_init(&empty);
    CHECK(replay_check(&empty, 0x0A, 1050) == REPLAY_ACCEPT);

    /* With the checkpoints loaded, no recorded frame gets in. */
    replay_t after;
    replay_init(&after);
    for (uint32_t i = 0; i < flash.n; i++) {
        replay_restore(&after, flash.cp[i].src, flash.cp[i].highest);
    }
    for (uint32_t c = 1000; c <= 1050u; c++) {
        CHECK(replay_check(&after, 0x0A, c) != REPLAY_ACCEPT);
    }
    CHECK(replay_check(&after, 0x0B, 7) != REPLAY_ACCEPT);

    /* The price: a few new frames right after the reboot are dropped too,
     * fewer than REPLAY_SAVE_STEP; then the sender gets through. */
    uint32_t dropped = 0;
    uint32_t c = 1051;
    while (replay_check(&after, 0x0A, c) != REPLAY_ACCEPT) {
        dropped++;
        c++;
    }
    CHECK(dropped < REPLAY_SAVE_STEP);
    CHECK(replay_check(&after, 0x0A, c + 1u) == REPLAY_ACCEPT);
}

static void test_replay_restore_edges(void)
{
    replay_t r;
    replay_init(&r);
    /* A checkpoint never moves a sender back. */
    CHECK(replay_check(&r, 0x0C, 500) == REPLAY_ACCEPT);
    replay_restore(&r, 0x0C, 100);
    CHECK(replay_check(&r, 0x0C, 501) == REPLAY_ACCEPT);
    /* Near the end of the counter space: no wrap to small numbers. */
    replay_restore(&r, 0x0D, UINT32_MAX - 2u);
    CHECK(replay_check(&r, 0x0D, 5) != REPLAY_ACCEPT);
    CHECK(replay_check(&r, 0x0D, UINT32_MAX) != REPLAY_ACCEPT);
    replay_restore(NULL, 1, 1);                       /* no crash */
    CHECK(replay_due(NULL, NULL, 0) == 0u);
}

static void test_seal_open_roundtrip(void)
{
    secure_ctx_t s;
    secure_init(&s, KEY, 0x00070000u, 0x0007FFFFu);
    mesh_packet_t p = make_header(0x4501, 37448);
    const char *msg = "msg 5";
    CHECK(secure_seal(&s, &p, (const uint8_t *)msg, 5) == SECURE_OK);
    CHECK(p.len == 5 + SECURE_OVERHEAD);
    CHECK(memcmp(&p.payload[SECURE_HEADER_SIZE], msg, 5) != 0);    /* not readable */
    CHECK(p.payload[0] == 0x00 && p.payload[2] == 0x07);           /* counter 0x00070000 */

    /* Through the radio and back: the frame survives serialization. */
    uint8_t frame[MESH_MAX_FRAME_SIZE];
    int n = mesh_packet_serialize(&p, frame, sizeof(frame));
    mesh_packet_t rx;
    CHECK(n > 0 && mesh_packet_parse(frame, (size_t)n, &rx) == MESH_OK);

    uint8_t text[SECURE_MAX_TEXT];
    uint8_t len = 0;
    uint32_t counter = 0;
    CHECK(secure_open(&s, &rx, text, &len, &counter) == SECURE_OK);
    CHECK(len == 5 && memcmp(text, msg, 5) == 0);
    CHECK(counter == 0x00070000u);
    CHECK(s.next_counter == 0x00070001u);
}

static void test_nonce_differs_between_senders(void)
{
    /* Two nodes may use the same counter value: the sender address in the
     * nonce must still make their key streams different. */
    secure_ctx_t s1, s2;
    secure_init(&s1, KEY, 42, 100);
    secure_init(&s2, KEY, 42, 100);
    mesh_packet_t p1 = make_header(0x0001, 7);
    mesh_packet_t p2 = make_header(0x0002, 7);
    CHECK(secure_seal(&s1, &p1, (const uint8_t *)"same text", 9) == SECURE_OK);
    CHECK(secure_seal(&s2, &p2, (const uint8_t *)"same text", 9) == SECURE_OK);
    CHECK(memcmp(&p1.payload[SECURE_HEADER_SIZE], &p2.payload[SECURE_HEADER_SIZE], 9) != 0);
}

static void test_nonce_differs_with_same_address(void)
{
    /* Every node's boot counter starts at 1, so two boards whose 16-bit
     * addresses collide would use the same src + counter. The node id
     * (from the 96-bit UID) must still keep their key streams apart. */
    secure_ctx_t s1, s2;
    secure_init(&s1, KEY, 0x00010000u, 0x0001FFFFu);
    secure_init(&s2, KEY, 0x00010000u, 0x0001FFFFu);
    uint32_t id1 = secure_node_id_from_uid(0x00470031u, 0x31385104u, 0x30393834u);
    uint32_t id2 = secure_node_id_from_uid(0x00470032u, 0x31385104u, 0x30393834u);
    CHECK(id1 != id2);
    secure_set_node_id(&s1, id1);
    secure_set_node_id(&s2, id2);
    mesh_packet_t p1 = make_header(0x4501, 7);
    mesh_packet_t p2 = make_header(0x4501, 7);
    CHECK(secure_seal(&s1, &p1, (const uint8_t *)"same text", 9) == SECURE_OK);
    CHECK(secure_seal(&s2, &p2, (const uint8_t *)"same text", 9) == SECURE_OK);
    CHECK(memcmp(&p1.payload[SECURE_HEADER_SIZE], &p2.payload[SECURE_HEADER_SIZE], 9) != 0);

    /* The id travels in the frame: any node with the key can open both. */
    secure_ctx_t r;
    secure_init(&r, KEY, 0x00050000u, 0x0005FFFFu);
    uint8_t text[SECURE_MAX_TEXT];
    uint8_t len = 0;
    uint32_t counter = 0;
    CHECK(secure_open(&r, &p1, text, &len, &counter) == SECURE_OK && len == 9);
    CHECK(secure_open(&r, &p2, text, &len, &counter) == SECURE_OK && len == 9);

    /* The id is in the nonce: changing it in the air breaks the tag. */
    p1.payload[SECURE_COUNTER_SIZE] ^= 0x01u;
    CHECK(secure_open(&r, &p1, text, &len, &counter) == SECURE_ERR_AUTH);
}

static void test_tampering_rejected_ttl_allowed(void)
{
    secure_ctx_t s;
    secure_init(&s, KEY, 1, 100);
    mesh_packet_t good = make_header(0x0E0C, 40490);
    CHECK(secure_seal(&s, &good, (const uint8_t *)"msg 0", 5) == SECURE_OK);

    uint8_t text[SECURE_MAX_TEXT];
    uint8_t len;
    uint32_t counter;
    mesh_packet_t p;

    /* A relay decrements the TTL: the tag must stay valid. */
    p = good; p.ttl = 1;
    CHECK(secure_open(&s, &p, text, &len, &counter) == SECURE_OK);

    /* Any authenticated header field changed: rejected. */
    p = good; p.src ^= 1;            CHECK(secure_open(&s, &p, text, &len, &counter) == SECURE_ERR_AUTH);
    p = good; p.dst = 0x1234;        CHECK(secure_open(&s, &p, text, &len, &counter) == SECURE_ERR_AUTH);
    p = good; p.msg_id++;            CHECK(secure_open(&s, &p, text, &len, &counter) == SECURE_ERR_AUTH);
    p = good; p.version = 1;         CHECK(secure_open(&s, &p, text, &len, &counter) == SECURE_ERR_AUTH);
    /* Counter, ciphertext or tag changed: rejected. */
    p = good; p.payload[0] ^= 1;     CHECK(secure_open(&s, &p, text, &len, &counter) == SECURE_ERR_AUTH);
    p = good; p.payload[5] ^= 0x80;  CHECK(secure_open(&s, &p, text, &len, &counter) == SECURE_ERR_AUTH);
    p = good; p.payload[p.len - 1] ^= 1;
    CHECK(secure_open(&s, &p, text, &len, &counter) == SECURE_ERR_AUTH);
    /* Truncated. */
    p = good; p.len = SECURE_OVERHEAD - 1;
    CHECK(secure_open(&s, &p, text, &len, &counter) == SECURE_ERR_FORMAT);

    /* Wrong key. */
    secure_ctx_t other;
    secure_init(&other, OTHER, 1, 100);
    CHECK(secure_open(&other, &good, text, &len, &counter) == SECURE_ERR_AUTH);
}

static void test_counter_range_and_args(void)
{
    secure_ctx_t s;
    secure_init(&s, KEY, 10, 11);
    CHECK(secure_remaining(&s) == 2);
    mesh_packet_t p = make_header(1, 1);
    CHECK(secure_seal(&s, &p, (const uint8_t *)"a", 1) == SECURE_OK);
    CHECK(secure_seal(&s, &p, (const uint8_t *)"b", 1) == SECURE_OK);
    CHECK(secure_remaining(&s) == 0);
    /* Never reuse a counter (= nonce): refuse instead. */
    CHECK(secure_seal(&s, &p, (const uint8_t *)"c", 1) == SECURE_ERR_EXHAUSTED);
    secure_set_range(&s, 0x00020000u, 0x0002FFFFu);
    CHECK(secure_seal(&s, &p, (const uint8_t *)"c", 1) == SECURE_OK);

    uint8_t big[SECURE_MAX_TEXT + 1] = { 0 };
    CHECK(secure_seal(&s, &p, big, SECURE_MAX_TEXT + 1) == SECURE_ERR_ARGS);
    CHECK(secure_seal(&s, &p, big, SECURE_MAX_TEXT) == SECURE_OK);   /* fits a full frame */
    CHECK(p.len == MESH_MAX_PAYLOAD);
    p.type = MESH_TYPE_DATA;
    CHECK(secure_seal(&s, &p, big, 1) == SECURE_ERR_ARGS);

    secure_init(&s, KEY, 0, UINT32_MAX);
    CHECK(secure_remaining(&s) == UINT32_MAX);
}

/* ---------------- Secure mesh nodes ---------------- */

static void make_node(mesh_app_t *app, uint16_t addr, const uint8_t *key, uint32_t boot)
{
    mesh_app_config_t cfg = mesh_app_default_config();
    cfg.period_ms = 1000000u;               /* no own messages unless asked */
    cfg.hello_period_ms = 0u;               /* no HELLOs: only the frames under test */
    mesh_app_init(app, addr, addr * 31u + boot, &cfg, 0);
    if (key != NULL) {
        mesh_app_enable_security(app, key, boot << 16, (boot << 16) | 0xFFFFu);
    }
}

/* Lets app send its next own message now; returns the frame length. */
static uint8_t own_frame(mesh_app_t *app, uint32_t now, uint8_t *frame)
{
    app->next_own_ms = now;
    uint8_t len = 0;
    mesh_app_tx_kind_t kind;
    CHECK(mesh_app_poll(app, now, frame, &len, &kind) == 1);
    CHECK(kind == MESH_APP_TX_OWN);
    return len;
}

static void test_secure_delivery_and_forward(void)
{
    mesh_app_t a, b;
    make_node(&a, 0x00A0, KEY, 1);
    make_node(&b, 0x00B0, KEY, 2);

    uint8_t frame[MESH_MAX_FRAME_SIZE];
    uint8_t len = own_frame(&a, 1000, frame);

    mesh_packet_t on_air;
    CHECK(mesh_packet_parse(frame, len, &on_air) == MESH_OK);
    CHECK(on_air.type == MESH_TYPE_SECURE_DATA);
    CHECK(!contains(on_air.payload, on_air.len, "msg 0"));   /* not in clear */

    mesh_app_rx_t rx;
    CHECK(mesh_app_on_frame(&b, frame, len, 0, 0, 1000, &rx) == MESH_APP_RX_HANDLED);
    CHECK(rx.secure == 1);
    CHECK(rx.actions == (MESH_ACTION_DELIVER | MESH_ACTION_FORWARD));
    CHECK(rx.text_len == 5 && memcmp(rx.text, "msg 0", 5) == 0);
    CHECK(rx.counter == (1u << 16));

    /* The forwarded copy is still valid for a third node (TTL changed). */
    uint8_t fwd[MESH_MAX_FRAME_SIZE];
    uint8_t flen = 0;
    mesh_app_tx_kind_t kind;
    int got = 0;
    for (uint32_t t = 1000; t <= 1000u + b.cfg.backoff_max_ms && !got; t++) {
        got = mesh_app_poll(&b, t, fwd, &flen, &kind);
    }
    CHECK(got && kind == MESH_APP_TX_FORWARD);
    mesh_app_t c;
    make_node(&c, 0x00C0, KEY, 3);
    CHECK(mesh_app_on_frame(&c, fwd, flen, 0, 0, 2100, &rx) == MESH_APP_RX_HANDLED);
    CHECK(rx.pkt.ttl == MESH_APP_DEFAULT_TTL - 1);
    CHECK(memcmp(rx.text, "msg 0", 5) == 0);
}

static void test_outsider_cannot_read_or_inject(void)
{
    mesh_app_t a, b, x, plain;
    make_node(&a, 0x00A0, KEY, 1);
    make_node(&b, 0x00B0, KEY, 2);
    make_node(&x, 0x00E1, OTHER, 9);      /* attacker with a guessed key */
    make_node(&plain, 0x00E2, NULL, 9);   /* attacker without encryption */

    uint8_t frame[MESH_MAX_FRAME_SIZE];
    mesh_app_rx_t rx;

    /* The attacker hears A but cannot read it. */
    uint8_t len = own_frame(&a, 1000, frame);
    CHECK(mesh_app_on_frame(&x, frame, len, 0, 0, 1000, &rx) == MESH_APP_RX_DROPPED);
    CHECK(rx.app_reason == MESH_APP_DROP_AUTH);
    CHECK(mesh_app_on_frame(&plain, frame, len, 0, 0, 1000, &rx) == MESH_APP_RX_DROPPED);
    CHECK(rx.app_reason == MESH_APP_DROP_AUTH);

    /* Frames made with another key are dropped and NOT forwarded. */
    len = own_frame(&x, 2000, frame);
    CHECK(mesh_app_on_frame(&b, frame, len, 0, 0, 2000, &rx) == MESH_APP_RX_DROPPED);
    CHECK(rx.app_reason == MESH_APP_DROP_AUTH);
    CHECK(mesh_app_queued(&b) == 0);

    /* Unencrypted frames are refused too (no downgrade). */
    len = own_frame(&plain, 3000, frame);
    CHECK(mesh_app_on_frame(&b, frame, len, 0, 0, 3000, &rx) == MESH_APP_RX_DROPPED);
    CHECK(rx.app_reason == MESH_APP_DROP_PLAINTEXT);
    CHECK(mesh_app_queued(&b) == 0);

    /* A changed destination is detected. The frame is re-serialized with a
     * correct CRC, so only the tag can catch it (as with an active attacker). */
    len = own_frame(&a, 4000, frame);
    mesh_packet_t p;
    CHECK(mesh_packet_parse(frame, len, &p) == MESH_OK);
    p.dst ^= 0x0001;
    uint8_t forged[MESH_MAX_FRAME_SIZE];
    int n = mesh_packet_serialize(&p, forged, sizeof(forged));
    CHECK(mesh_app_on_frame(&b, forged, (uint8_t)n, 0, 0, 4000, &rx) == MESH_APP_RX_DROPPED);
    CHECK(rx.app_reason == MESH_APP_DROP_AUTH);

    CHECK(b.cnt.dropped_auth == 2 && b.cnt.dropped_plain == 1);
    CHECK(b.cnt.delivered == 0);
}

static void test_recorded_frame_replayed_later(void)
{
    mesh_app_t a, b;
    make_node(&a, 0x00A0, KEY, 1);
    make_node(&b, 0x00B0, KEY, 2);
    mesh_app_rx_t rx;

    uint8_t recorded[MESH_MAX_FRAME_SIZE];
    uint8_t rec_len = own_frame(&a, 1000, recorded);
    CHECK(mesh_app_on_frame(&b, recorded, rec_len, 0, 0, 1000, &rx) == MESH_APP_RX_HANDLED);

    /* Right away the duplicate cache catches it. */
    CHECK(mesh_app_on_frame(&b, recorded, rec_len, 0, 0, 1001, &rx) == MESH_APP_RX_DROPPED);
    CHECK(rx.reason == MESH_DROP_DUPLICATE);

    /* Later: 40 messages from 10 other nodes push it out of the 32-entry
     * duplicate cache. The replay window (16 senders) still remembers A's
     * counter. (With more than 16 active senders A could be evicted there
     * too: a documented limitation, see test_replay_eviction.) */
    uint8_t frame[MESH_MAX_FRAME_SIZE];
    static mesh_app_t others[10];
    for (uint16_t i = 0; i < 10; i++) {
        make_node(&others[i], (uint16_t)(0x0100 + i), KEY, 5);
    }
    for (uint32_t k = 0; k < 40; k++) {
        uint8_t len = own_frame(&others[k % 10], 2000 + k, frame);
        CHECK(mesh_app_on_frame(&b, frame, len, 0, 0, 2000 + k, &rx) == MESH_APP_RX_HANDLED);
    }
    uint32_t queued_before = mesh_app_queued(&b);
    uint32_t full_before = b.cnt.queue_full;
    CHECK(mesh_app_on_frame(&b, recorded, rec_len, 0, 0, 3000, &rx) == MESH_APP_RX_DROPPED);
    CHECK(rx.app_reason == MESH_APP_DROP_REPLAY);
    CHECK(rx.queued == 0);                         /* not forwarded either */
    CHECK(mesh_app_queued(&b) == queued_before && b.cnt.queue_full == full_before);

    /* A's next real message is still welcome. */
    uint8_t len = own_frame(&a, 4000, frame);
    CHECK(mesh_app_on_frame(&b, frame, len, 0, 0, 4000, &rx) == MESH_APP_RX_HANDLED);
    CHECK(b.cnt.dropped_replay == 1);
}

static void test_counter_exhaustion_stops_sending(void)
{
    mesh_app_t a;
    make_node(&a, 0x00A0, NULL, 0);
    mesh_app_enable_security(&a, KEY, 5, 5);            /* one counter only */
    uint8_t frame[MESH_MAX_FRAME_SIZE];
    uint8_t len;
    mesh_app_tx_kind_t kind;

    own_frame(&a, 1000, frame);
    CHECK(mesh_app_counters_left(&a) == 0);
    a.next_own_ms = 2000;
    CHECK(mesh_app_poll(&a, 2000, frame, &len, &kind) == 0);   /* refuses */
    CHECK(a.cnt.seal_failed == 1);
    /* Counted once per skipped message, not on every poll. */
    for (uint32_t t = 2001; t < 2100; t++) {
        CHECK(mesh_app_poll(&a, t, frame, &len, &kind) == 0);
    }
    CHECK(a.cnt.seal_failed == 1);

    mesh_app_set_counter_range(&a, 0x00010000u, 0x0001FFFFu);  /* new boot range */
    CHECK(mesh_app_poll(&a, a.next_own_ms, frame, &len, &kind) == 1);
    CHECK(kind == MESH_APP_TX_OWN);
}

static void test_required_security_fails_closed(void)
{
    /* Encryption is required, but the key could not be switched on (e.g.
     * the boot counter in flash failed): no plaintext goes out or in. */
    mesh_app_t a, plain;
    make_node(&a, 0x00A0, NULL, 0);
    mesh_app_require_security(&a);
    make_node(&plain, 0x00E2, NULL, 0);
    uint8_t frame[MESH_MAX_FRAME_SIZE];
    uint8_t len;
    mesh_app_tx_kind_t kind;

    for (uint32_t k = 0; k < 3; k++) {
        a.next_own_ms = 1000u + k;
        CHECK(mesh_app_poll(&a, 1000u + k, frame, &len, &kind) == 0);
    }
    CHECK(a.cnt.own_sent == 0 && a.cnt.seal_failed == 3);

    mesh_app_rx_t rx;
    len = own_frame(&plain, 2000, frame);
    CHECK(mesh_app_on_frame(&a, frame, len, 0, 0, 2000, &rx) == MESH_APP_RX_DROPPED);
    CHECK(rx.app_reason == MESH_APP_DROP_PLAINTEXT);
    CHECK(mesh_app_queued(&a) == 0);
}

static void test_replay_does_not_enter_duplicate_cache(void)
{
    /* A burst of replayed frames must not push real entries out of the
     * duplicate cache. */
    mesh_app_t a, b;
    make_node(&a, 0x00A0, KEY, 1);
    make_node(&b, 0x00B0, KEY, 2);
    mesh_app_rx_t rx;
    uint8_t recorded[MESH_MAX_FRAME_SIZE];
    uint8_t rec_len = own_frame(&a, 1000, recorded);

    /* B sees the frame, then forgets it from the cache (40 other frames). */
    CHECK(mesh_app_on_frame(&b, recorded, rec_len, 0, 0, 1000, &rx) == MESH_APP_RX_HANDLED);
    uint8_t frame[MESH_MAX_FRAME_SIZE];
    static mesh_app_t others[10];
    for (uint16_t i = 0; i < 10; i++) {
        make_node(&others[i], (uint16_t)(0x0100 + i), KEY, 5);
    }
    for (uint32_t k = 0; k < 40; k++) {
        uint8_t len = own_frame(&others[k % 10], 2000 + k, frame);
        mesh_app_on_frame(&b, frame, len, 0, 0, 2000 + k, &rx);
    }
    mesh_packet_t pkt;
    CHECK(mesh_packet_parse(recorded, rec_len, &pkt) == MESH_OK);
    CHECK(!mesh_dedup_contains(&b.node.seen, pkt.src, pkt.msg_id));

    /* The replay is dropped and does NOT go back into the cache. */
    CHECK(mesh_app_on_frame(&b, recorded, rec_len, 0, 0, 3000, &rx) == MESH_APP_RX_DROPPED);
    CHECK(rx.app_reason == MESH_APP_DROP_REPLAY);
    CHECK(!mesh_dedup_contains(&b.node.seen, pkt.src, pkt.msg_id));

    /* A copy with ttl 0 (TTL is not under the tag) must not use up the
     * counter: the real frame that comes after it is still accepted. */
    uint8_t fresh[MESH_MAX_FRAME_SIZE];
    uint8_t fresh_len = own_frame(&a, 4000, fresh);
    mesh_packet_t p0;
    CHECK(mesh_packet_parse(fresh, fresh_len, &p0) == MESH_OK);
    p0.ttl = 0;
    uint8_t zero[MESH_MAX_FRAME_SIZE];
    int n = mesh_packet_serialize(&p0, zero, sizeof(zero));
    CHECK(n > 0);
    CHECK(mesh_app_on_frame(&b, zero, (uint8_t)n, 0, 0, 4000, &rx) == MESH_APP_RX_DROPPED);
    CHECK(rx.app_reason == MESH_APP_DROP_NONE);
    CHECK(mesh_app_on_frame(&b, fresh, fresh_len, 0, 0, 4001, &rx) == MESH_APP_RX_HANDLED);
}

static void test_tx_failed_is_counted(void)
{
    mesh_app_t a;
    make_node(&a, 0x00A0, KEY, 1);
    mesh_app_tx_failed(&a);
    mesh_app_tx_failed(NULL);
    CHECK(a.cnt.tx_failed == 1);
}

int main(void)
{
    test_replay_window();
    test_replay_eviction();
    test_replay_checkpoint_schedule();
    test_replay_survives_receiver_reboot();
    test_replay_restore_edges();
    test_seal_open_roundtrip();
    test_nonce_differs_between_senders();
    test_tampering_rejected_ttl_allowed();
    test_counter_range_and_args();
    test_secure_delivery_and_forward();
    test_outsider_cannot_read_or_inject();
    test_recorded_frame_replayed_later();
    test_counter_exhaustion_stops_sending();
    test_nonce_differs_with_same_address();
    test_required_security_fails_closed();
    test_replay_does_not_enter_duplicate_cache();
    test_tx_failed_is_counted();

    if (failures == 0) {
        printf("test_secure: all tests passed\n");
        return 0;
    }
    printf("test_secure: %d failure(s)\n", failures);
    return 1;
}
