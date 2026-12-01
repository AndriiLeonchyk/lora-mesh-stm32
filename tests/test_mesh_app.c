/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
/* Host tests for the mesh node application: time on air, duty-cycle
 * limiter, node addresses and a small simulated network (A - B - C in a
 * line, A and C out of range of each other). */
#include <stdio.h>
#include <string.h>

#include "airtime.h"
#include "duty_cycle.h"
#include "mesh_app.h"

static int failures = 0;

#define CHECK(cond)                                                  \
    do {                                                             \
        if (!(cond)) {                                               \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
            failures++;                                              \
        }                                                            \
    } while (0)

/* ---------------- Time on air ---------------- */

static void test_airtime_matches_python_tool(void)
{
    /* Reference values from tools/lora_airtime.py --selftest. */
    lora_params_t p = lora_params_default();
    CHECK(lora_airtime_us(20, &p) == 56576u);
    CHECK(lora_airtime_us(60, &p) == 112896u);
    p.sf = 9;
    CHECK(lora_airtime_us(20, &p) == 185344u);
    p.sf = 12;                                   /* LowDataRateOptimize on */
    CHECK(lora_airtime_us(20, &p) == 1318912u);

    /* A 6-byte ping measured 36 ms on hardware. */
    p = lora_params_default();
    uint32_t ping = lora_airtime_us(6, &p);
    CHECK(ping >= 35000u && ping <= 37000u);

    p.sf = 5;
    CHECK(lora_airtime_us(20, &p) == 0);          /* invalid */
    CHECK(lora_airtime_us(20, NULL) == 0);
}

/* ---------------- Duty cycle ---------------- */

static void test_duty_cycle_budget(void)
{
    duty_cycle_t d;
    duty_cycle_init(&d, 10, 1000, 0);             /* 1 %, 1 ms burst */
    CHECK(duty_cycle_try_consume(&d, 0, 600) == 1);
    CHECK(d.budget_us == 400);
    CHECK(duty_cycle_try_consume(&d, 0, 600) == 0);
    CHECK(duty_cycle_wait_ms(&d, 600) == 20);     /* 200 us missing / 10 us per ms */
    CHECK(duty_cycle_try_consume(&d, 19, 600) == 0);
    CHECK(duty_cycle_try_consume(&d, 20, 600) == 1);

    duty_cycle_update(&d, 1000000);               /* long idle: capped */
    CHECK(d.budget_us == 1000);
    CHECK(duty_cycle_wait_ms(&d, 2000) == UINT32_MAX);   /* bigger than the cap */

    /* Tick counter wrap-around. */
    duty_cycle_init(&d, 10, 100000, 0xFFFFFFF0u);
    d.budget_us = 0;
    duty_cycle_update(&d, 0x10u);                 /* 32 ms later */
    CHECK(d.budget_us == 320);
}

static void test_duty_cycle_long_run_stays_under_1_percent(void)
{
    /* Transmit 56.6 ms packets as often as allowed for one hour. */
    duty_cycle_t d;
    const uint32_t cap = 2000000u;
    duty_cycle_init(&d, 10, cap, 0);
    const uint32_t airtime = 56576u;
    uint64_t spent = 0;
    for (uint32_t t = 0; t < 3600000u; t++) {
        if (duty_cycle_try_consume(&d, t, airtime)) {
            spent += airtime;
        }
    }
    /* 1 % of an hour is 36 s, plus at most the initial burst. */
    CHECK(spent <= 36000000u + cap);
    CHECK(spent >= 36000000u - airtime);
}

/* ---------------- Addresses ---------------- */

static void test_addr_from_uid(void)
{
    uint16_t a = mesh_app_addr_from_uid(0x00360028u, 0x3436510Bu, 0x30333131u);
    uint16_t b = mesh_app_addr_from_uid(0x00360029u, 0x3436510Bu, 0x30333131u);
    CHECK(a == mesh_app_addr_from_uid(0x00360028u, 0x3436510Bu, 0x30333131u));
    CHECK(a != b);                                /* neighbouring IDs differ */
    for (uint32_t i = 0; i < 100000u; i++) {
        uint16_t x = mesh_app_addr_from_uid(i, i * 7u, ~i);
        if (x == 0x0000u || x == MESH_ADDR_BROADCAST) {
            CHECK(0);
            break;
        }
    }
}

/* ---------------- One node ---------------- */

static void test_own_message_schedule(void)
{
    mesh_app_t app;
    mesh_app_config_t cfg = mesh_app_default_config();
    cfg.hello_period_ms = 0u;                     /* only own messages here */
    mesh_app_init(&app, 0x1A2B, 12345u, &cfg, 0);

    uint8_t frame[MESH_MAX_FRAME_SIZE];
    uint8_t len = 0;
    mesh_app_tx_kind_t kind;

    CHECK(mesh_app_poll(&app, 0, frame, &len, &kind) == 0);       /* too early */
    uint32_t first = app.next_own_ms;
    CHECK(first >= 1000u && first <= 1000u + cfg.jitter_ms);
    CHECK(mesh_app_poll(&app, first, frame, &len, &kind) == 1);
    CHECK(kind == MESH_APP_TX_OWN);

    mesh_packet_t pkt;
    CHECK(mesh_packet_parse(frame, len, &pkt) == MESH_OK);
    CHECK(pkt.src == 0x1A2B);
    CHECK(pkt.dst == MESH_ADDR_BROADCAST);
    CHECK(pkt.ttl == MESH_APP_DEFAULT_TTL);
    CHECK(pkt.len == 5 && memcmp(pkt.payload, "msg 0", 5) == 0);

    /* Next one after period + jitter. */
    CHECK(app.next_own_ms >= first + cfg.period_ms);
    CHECK(app.next_own_ms <= first + cfg.period_ms + cfg.jitter_ms);
    CHECK(mesh_app_poll(&app, first + 1, frame, &len, &kind) == 0);
    CHECK(app.cnt.own_sent == 1);
}

static void test_invalid_and_argument_checks(void)
{
    mesh_app_t app;
    mesh_app_init(&app, 0x0001, 1u, NULL, 0);
    mesh_app_rx_t rx;

    const uint8_t junk[] = { 1, 2, 3 };
    CHECK(mesh_app_on_frame(&app, junk, sizeof(junk), 0, 0, 0, &rx) == MESH_APP_RX_INVALID);
    CHECK(rx.parse_status == MESH_ERR_TOO_SHORT);

    /* A valid frame with one corrupted byte. */
    mesh_app_t other;
    mesh_app_init(&other, 0x0002, 2u, NULL, 0);
    uint8_t frame[MESH_MAX_FRAME_SIZE];
    uint8_t len;
    mesh_app_tx_kind_t kind;
    CHECK(mesh_app_poll(&other, 5000, frame, &len, &kind) == 1);
    frame[MESH_HEADER_SIZE] ^= 0x01;
    CHECK(mesh_app_on_frame(&app, frame, len, 0, 0, 0, &rx) == MESH_APP_RX_INVALID);
    CHECK(rx.parse_status == MESH_ERR_CRC);
    CHECK(app.cnt.rx_invalid == 2);

    CHECK(mesh_app_on_frame(&app, NULL, 5, 0, 0, 0, &rx) == MESH_APP_RX_INVALID);
    CHECK(mesh_app_poll(&app, 0, NULL, &len, &kind) == 0);
}

static void test_forward_backoff_and_queue(void)
{
    mesh_app_config_t cfg = mesh_app_default_config();
    cfg.period_ms = 1000000u;                     /* keep own messages out of the way */
    mesh_app_t relay;
    mesh_app_init(&relay, 0x00B0, 7u, &cfg, 0);
    relay.next_own_ms = 1000000u;

    /* Five different nodes each send one broadcast. */
    uint8_t frames[5][MESH_MAX_FRAME_SIZE];
    uint8_t lens[5];
    for (int i = 0; i < 5; i++) {
        mesh_app_t src;
        mesh_app_init(&src, (uint16_t)(0x0100 + i), (uint32_t)(100 + i), NULL, 0);
        mesh_app_tx_kind_t kind;
        CHECK(mesh_app_poll(&src, 5000, frames[i], &lens[i], &kind) == 1);
    }

    mesh_app_rx_t rx;
    for (int i = 0; i < 5; i++) {
        CHECK(mesh_app_on_frame(&relay, frames[i], lens[i], 0, 0, 0, &rx) == MESH_APP_RX_HANDLED);
        CHECK(rx.actions == (MESH_ACTION_DELIVER | MESH_ACTION_FORWARD));
    }
    CHECK(mesh_app_queued(&relay) == MESH_APP_QUEUE_SIZE);
    CHECK(relay.cnt.queue_full == 1);             /* the fifth did not fit */

    /* Nothing goes out before the minimum backoff. */
    uint8_t out[MESH_MAX_FRAME_SIZE];
    uint8_t len;
    mesh_app_tx_kind_t kind;
    CHECK(mesh_app_poll(&relay, cfg.backoff_min_ms - 1, out, &len, &kind) == 0);

    /* All four are out by the maximum backoff, with TTL decreased. */
    int sent = 0;
    for (uint32_t t = cfg.backoff_min_ms; t <= cfg.backoff_max_ms; t++) {
        while (mesh_app_poll(&relay, t, out, &len, &kind)) {
            mesh_packet_t pkt;
            CHECK(kind == MESH_APP_TX_FORWARD);
            CHECK(mesh_packet_parse(out, len, &pkt) == MESH_OK);
            CHECK(pkt.ttl == MESH_APP_DEFAULT_TTL - 1);
            sent++;
        }
    }
    CHECK(sent == 4);
    CHECK(mesh_app_queued(&relay) == 0);
    CHECK(relay.cnt.forwarded == 4);
}

static void test_duty_cycle_holds_frames_back(void)
{
    mesh_app_config_t cfg = mesh_app_default_config();
    uint32_t frame_air = lora_airtime_us(MESH_HEADER_SIZE + 5 + MESH_CRC_SIZE, &cfg.radio);
    cfg.duty_cap_us = frame_air;                  /* budget for exactly one frame */
    cfg.period_ms = 100u;                         /* wants to send far too often */
    cfg.jitter_ms = 0u;
    cfg.hello_period_ms = 0u;

    mesh_app_t app;
    mesh_app_init(&app, 0x0042, 3u, &cfg, 0);
    uint8_t frame[MESH_MAX_FRAME_SIZE];
    uint8_t len;
    mesh_app_tx_kind_t kind;

    uint32_t first = app.next_own_ms;
    CHECK(mesh_app_poll(&app, first, frame, &len, &kind) == 1);
    /* 100 ms later it is due again, but the budget is empty. */
    CHECK(mesh_app_poll(&app, first + 100, frame, &len, &kind) == 0);
    CHECK(app.cnt.duty_waits == 1);
    CHECK(mesh_app_poll(&app, first + 101, frame, &len, &kind) == 0);
    CHECK(app.cnt.duty_waits == 1);               /* counted once per wait */

    /* 1 %: a ~46 ms frame needs ~4.6 s of silence. */
    uint32_t wait_ms = (frame_air + 9u) / 10u;
    CHECK(mesh_app_poll(&app, first + wait_ms - 10u, frame, &len, &kind) == 0);
    CHECK(mesh_app_poll(&app, first + wait_ms, frame, &len, &kind) == 1);
}

/* A forward that is due but does not fit the duty-cycle budget keeps its
 * turn: the node's own message and HELLO (smaller, less urgent) must not
 * go first and spend the budget. */
static void test_blocked_forward_keeps_its_turn(void)
{
    mesh_app_config_t cfg = mesh_app_default_config();
    mesh_app_t b;
    mesh_app_init(&b, 0x00B0, 2u, &cfg, 0);

    /* A long frame from A to forward... */
    mesh_packet_t p;
    memset(&p, 0, sizeof(p));
    p.version = MESH_PROTOCOL_VERSION;
    p.type = MESH_TYPE_DATA;
    p.src = 0x00A0;
    p.dst = MESH_ADDR_BROADCAST;
    p.ttl = 3;
    p.len = 200;
    uint8_t frame[MESH_MAX_FRAME_SIZE];
    int n = mesh_packet_serialize(&p, frame, sizeof(frame));
    mesh_app_rx_t rx;
    CHECK(mesh_app_on_frame(&b, frame, (uint8_t)n, -80, 7, 0, &rx) == MESH_APP_RX_HANDLED);
    CHECK(rx.queued == 1);

    /* ...while the own message and the HELLO are due too, and the budget
     * is only enough for a short frame. */
    uint32_t t = cfg.backoff_max_ms;
    b.next_own_ms = t;
    b.next_hello_ms = t;
    b.duty.budget_us = lora_airtime_us(MESH_HEADER_SIZE + 5 + MESH_CRC_SIZE, &cfg.radio);
    b.duty.last_ms = t;

    uint8_t len;
    mesh_app_tx_kind_t kind;
    CHECK(mesh_app_poll(&b, t, frame, &len, &kind) == 0);
    CHECK(b.cnt.forwarded == 0 && b.cnt.own_sent == 0 && b.cnt.hello_sent == 0);

    /* When the budget has grown, the forward goes first. */
    int sent = 0;
    for (uint32_t now = t + 1u; now < t + 60000u && !sent; now++) {
        sent = mesh_app_poll(&b, now, frame, &len, &kind);
    }
    CHECK(sent && kind == MESH_APP_TX_FORWARD);
}

/* ---------------- A small network ---------------- */

#define NET_NODES 3

typedef struct {
    mesh_app_t node[NET_NODES];
    int        link[NET_NODES][NET_NODES];    /* 1 = in radio range */
    /* delivered[i][j]: messages from node j delivered at node i */
    uint32_t   delivered[NET_NODES][NET_NODES];
    uint32_t   max_ttl_seen_at_c;
} net_t;

static int index_of(const net_t *n, uint16_t addr)
{
    for (int i = 0; i < NET_NODES; i++) {
        if (n->node[i].node.addr == addr) {
            return i;
        }
    }
    return -1;
}

static void net_run(net_t *n, uint32_t duration_ms)
{
    uint8_t frame[MESH_MAX_FRAME_SIZE];
    uint8_t len;
    mesh_app_tx_kind_t kind;

    for (uint32_t t = 0; t < duration_ms; t++) {
        for (int i = 0; i < NET_NODES; i++) {
            if (!mesh_app_poll(&n->node[i], t, frame, &len, &kind)) {
                continue;
            }
            /* Everyone in range hears it (no collisions in this model). */
            for (int j = 0; j < NET_NODES; j++) {
                if (j == i || !n->link[i][j]) {
                    continue;
                }
                mesh_app_rx_t rx;
                mesh_app_on_frame(&n->node[j], frame, len, 0, 0, t, &rx);
                if (rx.actions & MESH_ACTION_DELIVER) {
                    int src = index_of(n, rx.pkt.src);
                    if (src >= 0) {
                        n->delivered[j][src]++;
                    }
                }
            }
        }
    }
}

static void test_line_network_a_b_c(void)
{
    static net_t n;
    memset(&n, 0, sizeof(n));
    const uint16_t addr[NET_NODES] = { 0x00A0, 0x00B0, 0x00C0 };
    for (int i = 0; i < NET_NODES; i++) {
        mesh_app_init(&n.node[i], addr[i], (uint32_t)(1000 + 17 * i), NULL, 0);
    }
    /* A - B - C: A and C cannot hear each other. */
    n.link[0][1] = n.link[1][0] = 1;
    n.link[1][2] = n.link[2][1] = 1;

    net_run(&n, 120000u);                         /* two minutes */

    mesh_app_t *a = &n.node[0], *b = &n.node[1], *c = &n.node[2];

    /* Every node sent about 120 s / 11 s = 10 own messages. */
    for (int i = 0; i < NET_NODES; i++) {
        CHECK(n.node[i].cnt.own_sent >= 9 && n.node[i].cnt.own_sent <= 12);
    }

    /* C gets everything A sent, through B, exactly once each
     * (the last one may still be on its way). */
    CHECK(n.delivered[2][0] + 1 >= a->cnt.own_sent);
    CHECK(n.delivered[2][0] <= a->cnt.own_sent);
    CHECK(n.delivered[0][2] + 1 >= c->cnt.own_sent);
    CHECK(n.delivered[0][2] <= c->cnt.own_sent);

    /* B hears both directly. */
    CHECK(n.delivered[1][0] == a->cnt.own_sent);
    CHECK(n.delivered[1][2] == c->cnt.own_sent);

    /* B relays A's and C's messages; A and C relay B's and each other's. */
    CHECK(b->cnt.forwarded >= a->cnt.own_sent + c->cnt.own_sent - 2);

    /* A hears its own messages come back from B and drops them. */
    CHECK(a->cnt.dropped_own >= a->cnt.own_sent - 1);
    /* B hears C re-broadcast A's message (and A re-broadcast C's): duplicates. */
    CHECK(b->cnt.dropped_dup > 0);
    /* No frame was corrupted or lost to a full queue. */
    for (int i = 0; i < NET_NODES; i++) {
        CHECK(n.node[i].cnt.rx_invalid == 0);
        CHECK(n.node[i].cnt.queue_full == 0);
    }
}

int main(void)
{
    test_airtime_matches_python_tool();
    test_duty_cycle_budget();
    test_duty_cycle_long_run_stays_under_1_percent();
    test_addr_from_uid();
    test_own_message_schedule();
    test_invalid_and_argument_checks();
    test_forward_backoff_and_queue();
    test_duty_cycle_holds_frames_back();
    test_blocked_forward_keeps_its_turn();
    test_line_network_a_b_c();

    if (failures == 0) {
        printf("test_mesh_app: all tests passed\n");
        return 0;
    }
    printf("test_mesh_app: %d failure(s)\n", failures);
    return 1;
}
