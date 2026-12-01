/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
/* Host tests for the network simulator (platform/sim): the radio model
 * itself (collisions, half duplex, loss, switched-off nodes) and mesh
 * scenarios that need more than the two real boards: multi-hop over a
 * line, the TTL limit, a ring (loop) and a failing relay. */
#include <stdio.h>
#include <string.h>

#include "sim.h"

static int failures = 0;

#define CHECK(cond)                                                  \
    do {                                                             \
        if (!(cond)) {                                               \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
            failures++;                                              \
        }                                                            \
    } while (0)

static sim_t sim;   /* large: keep it off the stack */

/* No own messages and no HELLOs unless a test schedules them. */
static mesh_app_config_t quiet_config(void)
{
    mesh_app_config_t c = mesh_app_default_config();
    c.period_ms = 100000000u;
    c.hello_period_ms = 0u;
    return c;
}

static void quiet_start(sim_t *s, uint8_t count)
{
    mesh_app_config_t c = quiet_config();
    sim_init(s, count, 7u, &c);
    for (uint8_t i = 0; i < count; i++) {
        s->node[i].next_own_ms = 100000000u;
    }
}

/* ---------------- Radio model ---------------- */

static void test_single_frame_is_received(void)
{
    quiet_start(&sim, 2);
    sim_link(&sim, 0, 1, -70, 8, 0);
    sim.node[0].next_own_ms = 10;
    sim_run(&sim, 1000);
    CHECK(sim.stats[0].tx_frames == 1);
    CHECK(sim.stats[1].rx_ok == 1);
    CHECK(sim.delivered[1][0] == 1);
    CHECK(sim_delivery_permille(&sim, 1, 0) == 1000);
}

static void test_hidden_nodes_collide(void)
{
    /* A and C cannot hear each other, both reach B, and both start in the
     * same millisecond: B gets neither. */
    quiet_start(&sim, 3);
    sim_link(&sim, 0, 1, -70, 8, 0);
    sim_link(&sim, 1, 2, -70, 8, 0);
    sim.node[0].next_own_ms = 10;
    sim.node[2].next_own_ms = 10;
    sim_run(&sim, 1000);
    CHECK(sim.stats[1].rx_collision == 2);
    CHECK(sim.stats[1].rx_ok == 0);
    CHECK(sim.delivered[1][0] == 0 && sim.delivered[1][2] == 0);

    /* 1 s apart both arrive. (Closer than ~350 ms, C's frame could meet
     * B forwarding A's one after its 50..300 ms backoff.) */
    quiet_start(&sim, 3);
    sim_link(&sim, 0, 1, -70, 8, 0);
    sim_link(&sim, 1, 2, -70, 8, 0);
    sim.node[0].next_own_ms = 10;
    sim.node[2].next_own_ms = 1010;
    sim_run(&sim, 2000);
    CHECK(sim.stats[1].rx_collision == 0);
    CHECK(sim.delivered[1][0] == 1 && sim.delivered[1][2] == 1);
}

static void test_partial_overlap_collides(void)
{
    /* The second frame starts while the first is still on air (~46 ms). */
    quiet_start(&sim, 3);
    sim_link(&sim, 0, 1, -70, 8, 0);
    sim_link(&sim, 1, 2, -70, 8, 0);
    sim.node[0].next_own_ms = 10;
    sim.node[2].next_own_ms = 40;
    sim_run(&sim, 1000);
    CHECK(sim.stats[1].rx_collision == 2);
}

static void test_half_duplex(void)
{
    /* A and B talk at the same moment: neither hears the other. */
    quiet_start(&sim, 2);
    sim_link(&sim, 0, 1, -70, 8, 0);
    sim.node[0].next_own_ms = 10;
    sim.node[1].next_own_ms = 30;      /* starts while A's frame is on air */
    sim_run(&sim, 1000);
    CHECK(sim.stats[1].rx_half_duplex == 1);
    CHECK(sim.stats[0].rx_half_duplex == 1);
    CHECK(sim.delivered[0][1] == 0 && sim.delivered[1][0] == 0);
}

static void test_random_loss_and_switched_off(void)
{
    quiet_start(&sim, 2);
    sim_link(&sim, 0, 1, -70, 8, 1000);   /* every frame lost */
    sim.node[0].next_own_ms = 10;
    sim_run(&sim, 1000);
    CHECK(sim.stats[1].rx_random_loss == 1 && sim.stats[1].rx_ok == 0);

    quiet_start(&sim, 2);
    sim_link(&sim, 0, 1, -70, 8, 0);
    sim_set_alive(&sim, 1, 0);
    sim.node[0].next_own_ms = 10;
    sim.node[1].next_own_ms = 10;
    sim_run(&sim, 1000);
    CHECK(sim.stats[1].rx_while_off == 1);
    CHECK(sim.stats[1].tx_frames == 0);   /* a switched-off node is silent */
}

static void test_rssi_reaches_neighbor_table(void)
{
    mesh_app_config_t c = mesh_app_default_config();
    c.period_ms = 100000000u;
    sim_init(&sim, 2, 3u, &c);
    sim.node[0].next_own_ms = sim.node[1].next_own_ms = 100000000u;
    sim_link(&sim, 0, 1, -97, -4, 0);
    sim_run(&sim, 40000);
    const neighbor_t *n = neighbor_find(&sim.node[1].neighbors, sim.node[0].node.addr);
    CHECK(n != NULL && n->rssi_dbm == -97 && n->snr_db == -4);
}

/* ---------------- Mesh scenarios ---------------- */

/* Rare messages, so that neither duty cycle nor collisions dominate. */
static mesh_app_config_t sparse_config(uint8_t ttl)
{
    mesh_app_config_t c = mesh_app_default_config();
    c.period_ms = 60000u;
    c.jitter_ms = 20000u;
    c.ttl = ttl;
    return c;
}

static void test_line_ttl_limit(void)
{
    /* 0 - 1 - 2 - 3 - 4: node 4 is 4 hops from node 0. */
    mesh_app_config_t c = sparse_config(3);
    sim_init(&sim, 5, 11u, &c);
    sim_topology_line(&sim);
    sim_run(&sim, 1200000u);                       /* 20 minutes */
    CHECK(sim.node[0].cnt.own_sent >= 15);
    CHECK(sim_delivery_permille(&sim, 3, 0) >= 700);   /* 3 hops: reached */
    CHECK(sim.delivered[4][0] == 0);                    /* 4 hops: TTL 3 is not enough */

    c = sparse_config(4);
    sim_init(&sim, 5, 11u, &c);
    sim_topology_line(&sim);
    sim_run(&sim, 1200000u);
    CHECK(sim_delivery_permille(&sim, 4, 0) >= 700);    /* TTL 4 reaches the end */
    CHECK(sim_delivery_permille(&sim, 0, 4) >= 700);
}

static void test_ring_loop_ends(void)
{
    /* In a ring every message comes back around. The duplicate cache must
     * stop it: each node forwards each message at most once. */
    mesh_app_config_t c = sparse_config(6);
    sim_init(&sim, 6, 5u, &c);
    sim_topology_ring(&sim);
    sim_run(&sim, 1200000u);

    uint32_t all_sent = 0;
    for (uint8_t i = 0; i < sim.count; i++) {
        all_sent += sim.node[i].cnt.own_sent;
    }
    for (uint8_t i = 0; i < sim.count; i++) {
        uint32_t others = all_sent - sim.node[i].cnt.own_sent;
        CHECK(sim.node[i].cnt.forwarded <= others);
        CHECK(sim.node[i].cnt.dropped_dup > 0);          /* copies from both sides */
        CHECK(sim.node[i].cnt.queue_full == 0);
    }
}

static uint32_t ring_far_delivery(uint32_t backoff_max_ms)
{
    mesh_app_config_t c = sparse_config(6);
    c.backoff_max_ms = backoff_max_ms;
    sim_init(&sim, 6, 5u, &c);
    sim_topology_ring(&sim);
    sim_run(&sim, 1200000u);
    return sim_delivery_permille(&sim, 3, 0);
}

static void test_ring_copies_meet_and_collide(void)
{
    /* Node 3 is 3 hops from node 0 both ways round the ring. The two copies
     * travel with the same kind of delays, so they often reach node 3 at
     * the same moment and destroy each other: two paths, yet worse delivery
     * than one. A wider random backoff spreads them apart. (Measured with
     * this seed: ~53 % with 50..300 ms, 100 % with 50..1000 ms.) */
    uint32_t narrow = ring_far_delivery(300u);
    uint32_t wide = ring_far_delivery(1000u);
    CHECK(narrow < 800u);
    CHECK(wide >= 900u);
    CHECK(wide > narrow);
}

static void test_relay_failure(void)
{
    /* 0 - 1 - 2: the relay fails, the ends lose each other, and the
     * neighbor tables notice. */
    mesh_app_config_t c = sparse_config(3);
    c.hello_period_ms = 30000u;
    sim_init(&sim, 3, 9u, &c);
    sim_topology_line(&sim);
    sim_run(&sim, 600000u);
    uint32_t before = sim.delivered[2][0];
    CHECK(before >= 7);
    CHECK(neighbor_find(&sim.node[0].neighbors, sim.node[1].node.addr) != NULL);

    sim_set_alive(&sim, 1, 0);
    sim_run(&sim, 600000u);
    CHECK(sim.delivered[2][0] <= before + 1u);      /* at most one in flight */
    CHECK(neighbor_find(&sim.node[0].neighbors, sim.node[1].node.addr) == NULL);
    CHECK(sim.node[0].cnt.neighbors_lost == 1);

    /* The relay comes back: traffic flows again. */
    sim_set_alive(&sim, 1, 1);
    uint32_t after_off = sim.delivered[2][0];
    sim_run(&sim, 600000u);
    CHECK(sim.delivered[2][0] >= after_off + 7u);
}

static void test_same_seed_same_result(void)
{
    static sim_t other;
    sim_init(&sim, 6, 42u, NULL);
    sim_topology_full(&sim);
    sim_run(&sim, 120000u);
    sim_init(&other, 6, 42u, NULL);
    sim_topology_full(&other);
    sim_run(&other, 120000u);
    CHECK(memcmp(sim.stats, other.stats, sizeof(sim.stats)) == 0);
    CHECK(memcmp(sim.delivered, other.delivered, sizeof(sim.delivered)) == 0);
    CHECK(sim.air_full == 0);
}

int main(void)
{
    test_single_frame_is_received();
    test_hidden_nodes_collide();
    test_partial_overlap_collides();
    test_half_duplex();
    test_random_loss_and_switched_off();
    test_rssi_reaches_neighbor_table();
    test_line_ttl_limit();
    test_ring_loop_ends();
    test_ring_copies_meet_and_collide();
    test_relay_failure();
    test_same_seed_same_result();

    if (failures == 0) {
        printf("test_sim: all tests passed\n");
        return 0;
    }
    printf("test_sim: %d failure(s)\n", failures);
    return 1;
}
