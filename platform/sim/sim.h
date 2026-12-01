/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#ifndef MESH_SIM_H
#define MESH_SIM_H

/* Multi-node network simulator on a PC.
 *
 * Every virtual node runs the real node code (core/mesh_app.c), exactly as
 * on the STM32. Only the radio is simulated, with a simple but honest
 * model of what goes wrong on air:
 *
 *   - time on air: a frame occupies the channel for lora_airtime_us();
 *   - range: link[i][j] says whether node j hears node i, and with what RSSI;
 *   - collisions: if two frames overlap in time at a receiver, both are lost
 *     there (no capture effect). This also covers hidden nodes: A and C
 *     cannot hear each other, but both reach B;
 *   - half duplex: a node that is transmitting hears nothing, and starting
 *     a transmission aborts a frame it was receiving;
 *   - random loss: each link can drop a share of frames (fading, noise);
 *   - node failure: a node can be switched off and on at given times.
 *
 * Time runs in 1 ms steps. Everything is deterministic for a given seed,
 * so a scenario that fails can be run again and debugged. */

#include <stdint.h>

#include "mesh_app.h"

#define SIM_MAX_NODES   16u
#define SIM_MAX_AIR     32u     /* frames on air at the same time */

typedef struct {
    uint8_t  in_range;          /* 1 = the receiver hears the sender */
    int16_t  rssi_dbm;
    int8_t   snr_db;
    uint16_t loss_permille;     /* random loss on this link, 0..1000 */
} sim_link_t;

/* One frame on air, and for each node whether it is still receiving it
 * cleanly. */
typedef struct {
    uint8_t  used;
    uint8_t  sender;
    uint32_t start_ms;
    uint32_t end_ms;
    uint8_t  len;
    uint8_t  frame[MESH_MAX_FRAME_SIZE];
    uint8_t  ok[SIM_MAX_NODES];  /* 1 = no collision / abort at this node yet */
} sim_air_t;

typedef struct {
    uint32_t tx_frames;         /* frames this node put on air */
    uint32_t rx_ok;             /* frames received cleanly */
    uint32_t rx_collision;      /* lost to an overlapping frame */
    uint32_t rx_half_duplex;    /* lost because the node was transmitting */
    uint32_t rx_random_loss;    /* lost to the link's random loss */
    uint32_t rx_while_off;      /* not received: node switched off */
} sim_node_stats_t;

typedef struct {
    uint8_t          count;
    mesh_app_t       node[SIM_MAX_NODES];
    uint8_t          alive[SIM_MAX_NODES];
    uint32_t         tx_until[SIM_MAX_NODES];   /* busy transmitting until */
    sim_link_t       link[SIM_MAX_NODES][SIM_MAX_NODES]; /* [from][to] */
    sim_air_t        air[SIM_MAX_AIR];
    sim_node_stats_t stats[SIM_MAX_NODES];
    /* delivered[to][from]: messages from `from` delivered at `to` */
    uint32_t         delivered[SIM_MAX_NODES][SIM_MAX_NODES];
    uint32_t         air_full;  /* frames not sent: SIM_MAX_AIR too small */
    uint32_t         now_ms;
    uint32_t         rng;
} sim_t;

/* Creates `count` nodes with addresses 0x0101, 0x0102, ... and no links.
 * cfg may be NULL for the default node configuration. */
void sim_init(sim_t *s, uint8_t count, uint32_t seed, const mesh_app_config_t *cfg);

/* Two-way link between nodes a and b. */
void sim_link(sim_t *s, uint8_t a, uint8_t b, int16_t rssi_dbm, int8_t snr_db,
              uint16_t loss_permille);

/* Convenience topologies (two-way links, RSSI -80 dBm, SNR 7 dB, no loss). */
void sim_topology_line(sim_t *s);          /* 0 - 1 - 2 - ... */
void sim_topology_ring(sim_t *s);          /* line + last - 0 */
void sim_topology_full(sim_t *s);          /* everyone hears everyone */
void sim_topology_grid(sim_t *s, uint8_t width);  /* 4-neighbor grid */

void sim_set_alive(sim_t *s, uint8_t node, uint8_t alive);

/* Runs the network for duration_ms. */
void sim_run(sim_t *s, uint32_t duration_ms);

/* Index of the node with this address, or -1. */
int sim_index_of(const sim_t *s, uint16_t addr);

/* Share of messages from `from` delivered at `to`, in per mille of what
 * `from` sent (0 if it sent nothing). */
uint32_t sim_delivery_permille(const sim_t *s, uint8_t to, uint8_t from);

#endif /* MESH_SIM_H */
