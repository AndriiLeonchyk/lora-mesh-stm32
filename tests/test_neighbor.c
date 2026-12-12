/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
/* Host tests for the neighbor table (core/neighbor.c) and for HELLO frames
 * in the mesh node application (core/mesh_app.c). */
#include <stdio.h>
#include <string.h>

#include "mesh_app.h"
#include "neighbor.h"

static int failures = 0;

#define CHECK(cond)                                                  \
    do {                                                             \
        if (!(cond)) {                                               \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
            failures++;                                              \
        }                                                            \
    } while (0)

/* ---------------- Neighbor table ---------------- */

static void test_new_and_updated_neighbor(void)
{
    neighbor_table_t t;
    neighbor_init(&t, 10000);
    CHECK(neighbor_count(&t) == 0);

    CHECK(neighbor_on_hello(&t, 0x00A0, 100, -70, 8, 1000) == NEIGHBOR_NEW);
    CHECK(neighbor_on_hello(&t, 0x00A0, 101, -75, 6, 2000) == NEIGHBOR_UPDATED);
    CHECK(neighbor_count(&t) == 1);

    const neighbor_t *n = neighbor_find(&t, 0x00A0);
    CHECK(n != NULL);
    CHECK(n->rssi_dbm == -75 && n->snr_db == 6);      /* last HELLO */
    CHECK(n->first_seen_ms == 1000 && n->last_seen_ms == 2000);
    CHECK(n->heard == 2 && n->missed == 0);
    CHECK(neighbor_link_percent(n) == 100);
    CHECK(neighbor_find(&t, 0x00B0) == NULL);
}

static void test_lost_hellos_are_counted(void)
{
    neighbor_table_t t;
    neighbor_init(&t, 100000);
    neighbor_on_hello(&t, 0x00A0, 10, -80, 0, 0);
    neighbor_on_hello(&t, 0x00A0, 13, -80, 0, 1000);  /* 11 and 12 lost */
    const neighbor_t *n = neighbor_find(&t, 0x00A0);
    CHECK(n->heard == 2 && n->missed == 2);
    CHECK(neighbor_link_percent(n) == 50);

    /* Sequence numbers wrap around: 65535 -> 0 is the next one. */
    neighbor_init(&t, 100000);
    neighbor_on_hello(&t, 0x00A0, 65535, -80, 0, 0);
    neighbor_on_hello(&t, 0x00A0, 0, -80, 0, 1000);
    CHECK(neighbor_find(&t, 0x00A0)->missed == 0);

    /* The same HELLO heard twice is not counted twice. */
    CHECK(neighbor_on_hello(&t, 0x00A0, 0, -60, 3, 1100) == NEIGHBOR_REPEATED);
    n = neighbor_find(&t, 0x00A0);
    CHECK(n->heard == 2 && n->rssi_dbm == -60);
}

static void test_reboot_is_not_counted_as_loss(void)
{
    neighbor_table_t t;
    neighbor_init(&t, 100000);
    neighbor_on_hello(&t, 0x00A0, 500, -80, 0, 0);
    /* The sender rebooted and picked a new random start. */
    CHECK(neighbor_on_hello(&t, 0x00A0, 40000, -80, 0, 1000) == NEIGHBOR_UPDATED);
    CHECK(neighbor_find(&t, 0x00A0)->missed == 0);
    /* A step back is a reboot too. */
    neighbor_on_hello(&t, 0x00A0, 39000, -80, 0, 2000);
    CHECK(neighbor_find(&t, 0x00A0)->missed == 0);
    /* The largest gap still counted as losses. */
    neighbor_on_hello(&t, 0x00A0, (uint16_t)(39000 + NEIGHBOR_MAX_SEQ_GAP), -80, 0, 3000);
    CHECK(neighbor_find(&t, 0x00A0)->missed == NEIGHBOR_MAX_SEQ_GAP - 1);
}

static void test_expiry_and_tick_wrap(void)
{
    neighbor_table_t t;
    neighbor_init(&t, 5000);
    neighbor_on_hello(&t, 0x00A0, 1, -80, 0, 0xFFFFF000u);   /* just before the wrap */
    neighbor_on_hello(&t, 0x00B0, 1, -80, 0, 0x00000400u);   /* just after */

    /* 0x800 - 0xFFFFF000 = 0x1800 = 6144 ms > 5000: A goes, B (1024 ms) stays. */
    CHECK(neighbor_expire(&t, 0x00000800u) == 1);
    CHECK(neighbor_count(&t) == 1);
    CHECK(neighbor_find(&t, 0x00A0) == NULL);
    CHECK(neighbor_find(&t, 0x00B0) != NULL);

    CHECK(neighbor_expire(&t, 0x00000400u + 5000u) == 0);   /* exactly the timeout */
    CHECK(neighbor_expire(&t, 0x00000400u + 5001u) == 1);
    CHECK(neighbor_count(&t) == 0);

    /* After expiry the node is new again. */
    CHECK(neighbor_on_hello(&t, 0x00B0, 2, -80, 0, 20000) == NEIGHBOR_NEW);
}

static uint8_t next_hello(mesh_app_t *app, uint32_t from, uint32_t until,
                          uint8_t *frame, uint32_t *at);

/* A HELLO stamped a little after the time of the next expiry check (the
 * main loop reads the tick once, the radio handler later) is not taken
 * for a very old one. Bug seen on hardware: the neighbor was removed right
 * after its HELLO and found again as "new" 30 s later. */
static void test_hello_stamped_after_expiry_time_is_kept(void)
{
    neighbor_table_t t;
    neighbor_init(&t, 100000);
    CHECK(neighbor_on_hello(&t, 0x00A0, 1, -20, 9, 50001) == NEIGHBOR_NEW);
    CHECK(neighbor_expire(&t, 50000) == 0);
    CHECK(neighbor_count(&t) == 1);
    CHECK(neighbor_expire(&t, 50001 + 100000) == 0);
    CHECK(neighbor_expire(&t, 50001 + 100001) == 1);

    /* The same through the node, as on the board. */
    mesh_app_config_t cfg = mesh_app_default_config();
    mesh_app_t a, b;
    mesh_app_init(&a, 0x00A0, 11u, &cfg, 0);
    mesh_app_init(&b, 0x00B0, 22u, &cfg, 0);
    uint8_t frame[MESH_MAX_FRAME_SIZE];
    uint32_t at = 0;
    uint8_t len = next_hello(&a, 0, 5000, frame, &at);
    mesh_app_rx_t rx;
    CHECK(mesh_app_on_frame(&b, frame, len, -20, 9, at + 1u, &rx) == MESH_APP_RX_HANDLED);
    uint8_t out[MESH_MAX_FRAME_SIZE];
    uint8_t olen;
    mesh_app_tx_kind_t kind;
    mesh_app_poll(&b, at, out, &olen, &kind);
    CHECK(neighbor_find(&b.neighbors, 0x00A0) != NULL);
    CHECK(b.cnt.neighbors_lost == 0);
}

static void test_full_table_replaces_oldest(void)
{
    neighbor_table_t t;
    neighbor_init(&t, 10000);
    for (uint16_t i = 0; i < NEIGHBOR_MAX; i++) {
        CHECK(neighbor_on_hello(&t, (uint16_t)(0x0100 + i), 1, -80, 0, 1000u + i) == NEIGHBOR_NEW);
    }
    neighbor_on_hello(&t, 0x0100, 2, -80, 0, 5000);   /* 0x0100 is fresh again */

    /* Every entry was heard less than half the timeout (5 s) ago: a ninth
     * node is not stored, nobody is pushed out. */
    CHECK(neighbor_on_hello(&t, 0x0200, 1, -80, 0, 6000) == NEIGHBOR_TABLE_FULL);
    CHECK(neighbor_find(&t, 0x0200) == NULL);
    CHECK(neighbor_find(&t, 0x0101) != NULL);

    /* 0x0101 has now been silent for 6 s: it is replaced. */
    CHECK(neighbor_on_hello(&t, 0x0200, 1, -80, 0, 7002) == NEIGHBOR_NEW);
    CHECK(neighbor_count(&t) == NEIGHBOR_MAX);
    CHECK(neighbor_find(&t, 0x0101) == NULL);
    CHECK(neighbor_find(&t, 0x0100) != NULL);
    CHECK(neighbor_find(&t, 0x0200) != NULL);
}

/* HELLOs from made-up addresses must not push real neighbors out. */
static void test_fake_hellos_do_not_flush_table(void)
{
    neighbor_table_t t;
    neighbor_init(&t, 100000);
    for (uint16_t i = 0; i < NEIGHBOR_MAX; i++) {
        neighbor_on_hello(&t, (uint16_t)(0x0100 + i), 1, -80, 0, 0);
    }
    /* Real neighbors send a HELLO every 30 s, an attacker every second. */
    uint16_t fake = 0x7000;
    for (uint32_t now = 1000; now <= 120000; now += 1000) {
        CHECK(neighbor_on_hello(&t, fake++, 1, -60, 0, now) == NEIGHBOR_TABLE_FULL);
        if (now % 30000u == 0u) {
            for (uint16_t i = 0; i < NEIGHBOR_MAX; i++) {
                neighbor_on_hello(&t, (uint16_t)(0x0100 + i), (uint16_t)(1 + now / 30000u),
                                  -80, 0, now);
            }
        }
    }
    for (uint16_t i = 0; i < NEIGHBOR_MAX; i++) {
        CHECK(neighbor_find(&t, (uint16_t)(0x0100 + i)) != NULL);
    }
}

/* HELLOs are never forwarded, so a HELLO with our own address comes from
 * another node that has the same address. */
static void test_hello_with_own_address_is_a_conflict(void)
{
    mesh_app_config_t cfg = mesh_app_default_config();
    mesh_app_t a, twin;
    mesh_app_init(&a, 0x00A0, 1, &cfg, 0);
    mesh_app_init(&twin, 0x00A0, 2, &cfg, 0);
    uint8_t frame[MESH_MAX_FRAME_SIZE];
    uint8_t len = 0;
    mesh_app_tx_kind_t kind = MESH_APP_TX_OWN;
    twin.next_own_ms = 100000u;
    CHECK(mesh_app_poll(&twin, 5000, frame, &len, &kind) == 1 && kind == MESH_APP_TX_HELLO);
    mesh_app_rx_t rx;
    CHECK(mesh_app_on_frame(&a, frame, len, -70, 5, 5000, &rx) == MESH_APP_RX_DROPPED);
    CHECK(rx.reason == MESH_DROP_OWN);
    CHECK(a.cnt.addr_conflicts == 1);
    CHECK(neighbor_count(&a.neighbors) == 0);
}

static void test_invalid_arguments(void)
{
    neighbor_table_t t;
    neighbor_init(&t, 1000);
    CHECK(neighbor_on_hello(NULL, 0x00A0, 1, 0, 0, 0) == NEIGHBOR_ERR_ARGS);
    CHECK(neighbor_on_hello(&t, 0x0000, 1, 0, 0, 0) == NEIGHBOR_ERR_ARGS);
    CHECK(neighbor_on_hello(&t, MESH_ADDR_BROADCAST, 1, 0, 0, 0) == NEIGHBOR_ERR_ARGS);
    CHECK(neighbor_count(&t) == 0);
    CHECK(neighbor_at(&t, 0) == NULL);
    CHECK(neighbor_at(&t, NEIGHBOR_MAX) == NULL);
    CHECK(neighbor_count(NULL) == 0 && neighbor_expire(NULL, 0) == 0);
    CHECK(neighbor_link_percent(NULL) == 0);
}

/* ---------------- HELLO in the node application ---------------- */

/* Polls until a HELLO comes out; returns its length (0 if none by `until`). */
static uint8_t next_hello(mesh_app_t *app, uint32_t from, uint32_t until,
                          uint8_t *frame, uint32_t *at)
{
    uint8_t len = 0;
    mesh_app_tx_kind_t kind;
    for (uint32_t t = from; t <= until; t++) {
        if (mesh_app_poll(app, t, frame, &len, &kind) && kind == MESH_APP_TX_HELLO) {
            *at = t;
            return len;
        }
    }
    return 0;
}

static void test_hello_frame_format(void)
{
    mesh_app_config_t cfg = mesh_app_default_config();
    cfg.period_ms = 1000000u;                       /* no own messages */
    mesh_app_t a;
    mesh_app_init(&a, 0x00A0, 11u, &cfg, 0);

    uint8_t frame[MESH_MAX_FRAME_SIZE];
    uint32_t t1 = 0, t2 = 0;
    uint8_t len = next_hello(&a, 0, 5000, frame, &t1);
    CHECK(len == MESH_HEADER_SIZE + MESH_CRC_SIZE);
    CHECK(t1 >= 500u && t1 <= 500u + cfg.jitter_ms);   /* soon after boot */

    mesh_packet_t p;
    CHECK(mesh_packet_parse(frame, len, &p) == MESH_OK);
    CHECK(p.type == MESH_TYPE_HELLO && p.src == 0x00A0);
    CHECK(p.dst == MESH_ADDR_BROADCAST && p.ttl == 1 && p.len == 0);
    uint16_t seq1 = p.msg_id;

    /* The next one a period (+ jitter) later, with the next sequence number. */
    len = next_hello(&a, t1 + 1, t1 + cfg.hello_period_ms + cfg.jitter_ms, frame, &t2);
    CHECK(len > 0);
    CHECK(t2 >= t1 + cfg.hello_period_ms);
    CHECK(mesh_packet_parse(frame, len, &p) == MESH_OK);
    CHECK(p.msg_id == (uint16_t)(seq1 + 1u));
    CHECK(a.cnt.hello_sent == 2);
}

static void test_hello_disabled(void)
{
    mesh_app_config_t cfg = mesh_app_default_config();
    cfg.period_ms = 1000000u;
    cfg.hello_period_ms = 0u;
    mesh_app_t a;
    mesh_app_init(&a, 0x00A0, 11u, &cfg, 0);
    uint8_t frame[MESH_MAX_FRAME_SIZE];
    uint32_t at = 0;
    CHECK(next_hello(&a, 0, 100000, frame, &at) == 0);
}

static void test_hello_received(void)
{
    mesh_app_config_t cfg = mesh_app_default_config();
    cfg.period_ms = 1000000u;
    mesh_app_t a, b;
    mesh_app_init(&a, 0x00A0, 11u, &cfg, 0);
    mesh_app_init(&b, 0x00B0, 22u, &cfg, 0);

    uint8_t frame[MESH_MAX_FRAME_SIZE];
    uint32_t at = 0;
    uint8_t len = next_hello(&a, 0, 5000, frame, &at);

    mesh_app_rx_t rx;
    CHECK(mesh_app_on_frame(&b, frame, len, -72, 9, at, &rx) == MESH_APP_RX_HANDLED);
    CHECK(rx.hello == 1 && rx.neighbor == NEIGHBOR_NEW);
    CHECK(rx.actions == MESH_ACTION_DROP);           /* not delivered, not forwarded */
    CHECK(mesh_app_queued(&b) == 0);
    CHECK(b.cnt.hello_rx == 1 && b.cnt.delivered == 0);

    const neighbor_t *n = neighbor_find(&b.neighbors, 0x00A0);
    CHECK(n != NULL && n->rssi_dbm == -72 && n->snr_db == 9);

    /* HELLOs stay out of the duplicate cache. */
    CHECK(b.node.seen.count == 0);
    CHECK(mesh_app_on_frame(&b, frame, len, -70, 9, at + 1, &rx) == MESH_APP_RX_HANDLED);
    CHECK(rx.neighbor == NEIGHBOR_REPEATED);

    /* A HELLO with our own address: someone else uses it. */
    CHECK(mesh_app_on_frame(&a, frame, len, -70, 9, at, &rx) == MESH_APP_RX_DROPPED);
    CHECK(rx.reason == MESH_DROP_OWN);
    CHECK(neighbor_count(&a.neighbors) == 0);
}

static void test_hello_with_encryption_on(void)
{
    /* HELLOs are sent in clear even when DATA is encrypted (see
     * docs/security.md), so nodes still find each other. */
    static const uint8_t key[SECURE_KEY_SIZE] = { 1, 2, 3, 4, 5, 6, 7, 8,
                                                  9, 10, 11, 12, 13, 14, 15, 16 };
    mesh_app_config_t cfg = mesh_app_default_config();
    cfg.period_ms = 1000000u;
    mesh_app_t a, b;
    mesh_app_init(&a, 0x00A0, 11u, &cfg, 0);
    mesh_app_init(&b, 0x00B0, 22u, &cfg, 0);
    mesh_app_enable_security(&a, key, 0x10000u, 0x1FFFFu);
    mesh_app_enable_security(&b, key, 0x20000u, 0x2FFFFu);

    uint8_t frame[MESH_MAX_FRAME_SIZE];
    uint32_t at = 0;
    uint8_t len = next_hello(&a, 0, 5000, frame, &at);
    mesh_app_rx_t rx;
    CHECK(mesh_app_on_frame(&b, frame, len, -80, 2, at, &rx) == MESH_APP_RX_HANDLED);
    CHECK(rx.hello == 1);
    CHECK(b.cnt.dropped_plain == 0);
    CHECK(mesh_app_counters_left(&a) == 0x10000u);    /* no counter used */
}

/* ---------------- A - B - C network ---------------- */

#define NET_NODES 3

/* Runs the nodes for duration_ms; link[i][j] = 1 if j hears i.
 * alive[i] = 0 switches node i off. */
static void net_run(mesh_app_t *node, const int link[NET_NODES][NET_NODES],
                    const int *alive, uint32_t from, uint32_t duration_ms)
{
    uint8_t frame[MESH_MAX_FRAME_SIZE];
    uint8_t len;
    mesh_app_tx_kind_t kind;
    for (uint32_t t = from; t < from + duration_ms; t++) {
        for (int i = 0; i < NET_NODES; i++) {
            if (!alive[i]) {
                continue;
            }
            if (!mesh_app_poll(&node[i], t, frame, &len, &kind)) {
                continue;
            }
            for (int j = 0; j < NET_NODES; j++) {
                if (j != i && alive[j] && link[i][j]) {
                    mesh_app_rx_t rx;
                    mesh_app_on_frame(&node[j], frame, len, (int16_t)(-60 - 10 * i), 5, t, &rx);
                }
            }
        }
    }
}

static void test_neighbors_in_a_line_and_lost_node(void)
{
    static mesh_app_t node[NET_NODES];
    const uint16_t addr[NET_NODES] = { 0x00A0, 0x00B0, 0x00C0 };
    for (int i = 0; i < NET_NODES; i++) {
        mesh_app_init(&node[i], addr[i], (uint32_t)(77 + 13 * i), NULL, 0);
    }
    /* A - B - C: A and C cannot hear each other. */
    const int link[NET_NODES][NET_NODES] = { { 0, 1, 0 }, { 1, 0, 1 }, { 0, 1, 0 } };
    int alive[NET_NODES] = { 1, 1, 1 };

    net_run(node, link, alive, 0, 70000u);

    /* HELLO is one hop: A and C see only B, B sees both.
     * (C does receive A's DATA through B, but that does not make A a neighbor.) */
    CHECK(neighbor_count(&node[0].neighbors) == 1);
    CHECK(neighbor_find(&node[0].neighbors, 0x00B0) != NULL);
    CHECK(neighbor_count(&node[1].neighbors) == 2);
    CHECK(neighbor_count(&node[2].neighbors) == 1);
    CHECK(neighbor_find(&node[2].neighbors, 0x00A0) == NULL);
    CHECK(node[0].cnt.delivered > 0 && node[2].cnt.delivered > 0);

    /* No loss in this model, and RSSI is the sender's. */
    const neighbor_t *a_at_b = neighbor_find(&node[1].neighbors, 0x00A0);
    CHECK(a_at_b != NULL && a_at_b->missed == 0 && a_at_b->heard >= 3);
    CHECK(a_at_b->rssi_dbm == -60);
    CHECK(neighbor_find(&node[1].neighbors, 0x00C0)->rssi_dbm == -80);

    /* C is switched off. After the timeout B forgets it, A is still there. */
    alive[2] = 0;
    net_run(node, link, alive, 70000u, node[1].cfg.neighbor_timeout_ms + 5000u);
    CHECK(neighbor_find(&node[1].neighbors, 0x00C0) == NULL);
    CHECK(neighbor_find(&node[1].neighbors, 0x00A0) != NULL);
    CHECK(node[1].cnt.neighbors_lost == 1);

    /* HELLOs did not crowd out DATA forwards or corrupt anything. */
    for (int i = 0; i < 2; i++) {
        CHECK(node[i].cnt.queue_full == 0);
        CHECK(node[i].cnt.rx_invalid == 0);
    }
}

int main(void)
{
    test_new_and_updated_neighbor();
    test_lost_hellos_are_counted();
    test_reboot_is_not_counted_as_loss();
    test_expiry_and_tick_wrap();
    test_full_table_replaces_oldest();
    test_fake_hellos_do_not_flush_table();
    test_hello_with_own_address_is_a_conflict();
    test_hello_stamped_after_expiry_time_is_kept();
    test_invalid_arguments();
    test_hello_frame_format();
    test_hello_disabled();
    test_hello_received();
    test_hello_with_encryption_on();
    test_neighbors_in_a_line_and_lost_node();

    if (failures == 0) {
        printf("test_neighbor: all tests passed\n");
        return 0;
    }
    printf("test_neighbor: %d failure(s)\n", failures);
    return 1;
}
