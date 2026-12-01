/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#include "sim.h"

#include <stddef.h>
#include <string.h>

#include "airtime.h"

#define SIM_DEFAULT_RSSI_DBM  (-80)
#define SIM_DEFAULT_SNR_DB    7
#define SIM_FIRST_ADDR        0x0101u

/* What happened to a frame at one receiver (sim_air_t.ok). */
enum {
    RX_NOT_IN_RANGE = 0,
    RX_CLEAN,
    RX_COLLISION,
    RX_HALF_DUPLEX
};

static uint32_t next_random(sim_t *s)
{
    uint32_t x = s->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    s->rng = x;
    return x;
}

void sim_init(sim_t *s, uint8_t count, uint32_t seed, const mesh_app_config_t *cfg)
{
    if (s == NULL) {
        return;
    }
    memset(s, 0, sizeof(*s));
    s->count = (count > SIM_MAX_NODES) ? (uint8_t)SIM_MAX_NODES : count;
    s->rng = (seed != 0u) ? seed : 0x2545F491u;
    for (uint8_t i = 0; i < s->count; i++) {
        /* Each node gets its own seed, so backoffs and jitter differ. */
        mesh_app_init(&s->node[i], (uint16_t)(SIM_FIRST_ADDR + i),
                      next_random(s) ^ (i + 1u), cfg, 0);
        s->alive[i] = 1;
    }
}

void sim_link(sim_t *s, uint8_t a, uint8_t b, int16_t rssi_dbm, int8_t snr_db,
              uint16_t loss_permille)
{
    if (s == NULL || a >= s->count || b >= s->count || a == b) {
        return;
    }
    sim_link_t l = { 1, rssi_dbm, snr_db, (loss_permille > 1000u) ? 1000u : loss_permille };
    s->link[a][b] = l;
    s->link[b][a] = l;
}

static void link_default(sim_t *s, uint8_t a, uint8_t b)
{
    sim_link(s, a, b, SIM_DEFAULT_RSSI_DBM, SIM_DEFAULT_SNR_DB, 0);
}

void sim_topology_line(sim_t *s)
{
    for (uint8_t i = 0; s != NULL && i + 1u < s->count; i++) {
        link_default(s, i, (uint8_t)(i + 1u));
    }
}

void sim_topology_ring(sim_t *s)
{
    sim_topology_line(s);
    if (s != NULL && s->count > 2u) {
        link_default(s, (uint8_t)(s->count - 1u), 0);
    }
}

void sim_topology_full(sim_t *s)
{
    for (uint8_t i = 0; s != NULL && i < s->count; i++) {
        for (uint8_t j = (uint8_t)(i + 1u); j < s->count; j++) {
            link_default(s, i, j);
        }
    }
}

void sim_topology_grid(sim_t *s, uint8_t width)
{
    if (s == NULL || width == 0u) {
        return;
    }
    for (uint8_t i = 0; i < s->count; i++) {
        if ((i % width) + 1u < width && i + 1u < s->count) {
            link_default(s, i, (uint8_t)(i + 1u));        /* right */
        }
        if (i + width < s->count) {
            link_default(s, i, (uint8_t)(i + width));     /* down */
        }
    }
}

void sim_set_alive(sim_t *s, uint8_t node, uint8_t alive)
{
    if (s != NULL && node < s->count) {
        s->alive[node] = alive ? 1u : 0u;
    }
}

int sim_index_of(const sim_t *s, uint16_t addr)
{
    for (uint8_t i = 0; s != NULL && i < s->count; i++) {
        if (s->node[i].node.addr == addr) {
            return i;
        }
    }
    return -1;
}

uint32_t sim_delivery_permille(const sim_t *s, uint8_t to, uint8_t from)
{
    if (s == NULL || to >= s->count || from >= s->count) {
        return 0;
    }
    uint32_t sent = s->node[from].cnt.own_sent;
    return (sent == 0u) ? 0u : (s->delivered[to][from] * 1000u) / sent;
}

/* A frame has left the air: every node in range either receives it or
 * loses it for the reason recorded while it was on air. */
static void finish_frame(sim_t *s, sim_air_t *a)
{
    for (uint8_t j = 0; j < s->count; j++) {
        if (a->ok[j] == RX_NOT_IN_RANGE) {
            continue;
        }
        sim_node_stats_t *st = &s->stats[j];
        const sim_link_t *l = &s->link[a->sender][j];
        if (!s->alive[j]) {
            st->rx_while_off++;
        } else if (a->ok[j] == RX_COLLISION) {
            st->rx_collision++;
        } else if (a->ok[j] == RX_HALF_DUPLEX) {
            st->rx_half_duplex++;
        } else if (l->loss_permille > 0u && next_random(s) % 1000u < l->loss_permille) {
            st->rx_random_loss++;
        } else {
            st->rx_ok++;
            mesh_app_rx_t rx;
            mesh_app_on_frame(&s->node[j], a->frame, a->len, l->rssi_dbm, l->snr_db,
                              s->now_ms, &rx);
            if (rx.actions & MESH_ACTION_DELIVER) {
                int from = sim_index_of(s, rx.pkt.src);
                if (from >= 0) {
                    s->delivered[j][from]++;
                }
            }
        }
    }
    a->used = 0;
}

/* Node i starts to transmit: put the frame on air and work out, for every
 * node in range, whether it can receive it. */
static void start_frame(sim_t *s, uint8_t i, const uint8_t *frame, uint8_t len)
{
    uint32_t air_ms = (lora_airtime_us(len, &s->node[i].cfg.radio) + 999u) / 1000u;
    if (air_ms == 0u) {
        air_ms = 1u;
    }
    s->tx_until[i] = s->now_ms + air_ms;
    s->stats[i].tx_frames++;

    sim_air_t *a = NULL;
    for (uint32_t k = 0; k < SIM_MAX_AIR; k++) {
        if (!s->air[k].used) {
            a = &s->air[k];
            break;
        }
    }

    /* Half duplex: the sender stops receiving whatever was on air for it. */
    for (uint32_t k = 0; k < SIM_MAX_AIR; k++) {
        if (s->air[k].used && s->air[k].ok[i] == RX_CLEAN) {
            s->air[k].ok[i] = RX_HALF_DUPLEX;
        }
    }

    if (a == NULL) {
        s->air_full++;          /* model limit, not a radio effect */
        return;
    }
    memset(a, 0, sizeof(*a));
    a->used = 1;
    a->sender = i;
    a->start_ms = s->now_ms;
    a->end_ms = s->now_ms + air_ms;
    a->len = len;
    memcpy(a->frame, frame, len);

    for (uint8_t j = 0; j < s->count; j++) {
        if (j == i || !s->link[i][j].in_range) {
            continue;
        }
        a->ok[j] = RX_CLEAN;
        if (s->tx_until[j] > s->now_ms) {
            a->ok[j] = RX_HALF_DUPLEX;      /* j is talking itself */
        }
        /* Any other frame that j hears right now collides with this one. */
        for (uint32_t k = 0; k < SIM_MAX_AIR; k++) {
            sim_air_t *o = &s->air[k];
            if (o == a || !o->used || o->ok[j] == RX_NOT_IN_RANGE) {
                continue;
            }
            if (o->ok[j] == RX_CLEAN) {
                o->ok[j] = RX_COLLISION;
            }
            if (a->ok[j] == RX_CLEAN) {
                a->ok[j] = RX_COLLISION;
            }
        }
    }
}

void sim_run(sim_t *s, uint32_t duration_ms)
{
    if (s == NULL) {
        return;
    }
    uint8_t frame[MESH_MAX_FRAME_SIZE];
    uint8_t len;
    mesh_app_tx_kind_t kind;
    uint32_t end = s->now_ms + duration_ms;

    for (; s->now_ms < end; s->now_ms++) {
        /* 1. Frames that end now are received (before anything starts, so
         *    a frame that starts in the same millisecond does not overlap). */
        for (uint32_t k = 0; k < SIM_MAX_AIR; k++) {
            if (s->air[k].used && s->air[k].end_ms <= s->now_ms) {
                finish_frame(s, &s->air[k]);
            }
        }
        /* 2. Nodes that are on and not transmitting may start a frame. */
        for (uint8_t i = 0; i < s->count; i++) {
            if (!s->alive[i] || s->tx_until[i] > s->now_ms) {
                continue;
            }
            if (mesh_app_poll(&s->node[i], s->now_ms, frame, &len, &kind)) {
                start_frame(s, i, frame, len);
            }
        }
    }
}
