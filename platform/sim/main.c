/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
/* Command-line network simulator: runs a scenario and prints what every
 * node sent, received and lost, and how many messages reached each node.
 *
 *   mesh_sim <scenario> [seconds] [seed] [loss_permille] [period_s] [ttl] [backoff_max_ms]
 *
 * period_s is how often every node sends its own message (default 10 s),
 * ttl is the hop limit of own messages (default 3), backoff_max_ms the
 * longest random delay before a forward (default 1000 ms).
 *
 * Scenarios:
 *   line    5 nodes in a line: multi-hop delivery 0 -> 4
 *   ring    6 nodes in a ring: two paths, loops ended by the duplicate cache
 *   grid    3 x 3 grid; the centre node fails half way through
 *   dense   8 nodes all in range of each other: collisions and duty cycle
 *   hidden  3 nodes A - B - C: A and C cannot hear each other (hidden nodes)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sim.h"

#define DEFAULT_SECONDS  600u
#define DEFAULT_SEED     1u

static sim_t sim;   /* ~60 KB: static, not on the stack */

static void print_nodes(const sim_t *s)
{
    printf("\n%-6s %5s %5s %5s %5s %6s %6s %5s %5s %6s %5s %4s\n",
           "node", "own", "fwd", "hello", "rx ok", "collis", "halfdx", "loss",
           "dup", "duty w", "qfull", "nbrs");
    for (uint8_t i = 0; i < s->count; i++) {
        const mesh_app_counters_t *c = &s->node[i].cnt;
        const sim_node_stats_t *st = &s->stats[i];
        printf("%04X%s %5lu %5lu %5lu %5lu %6lu %6lu %5lu %5lu %6lu %5lu %4lu\n",
               (unsigned)s->node[i].node.addr, s->alive[i] ? "  " : " x",
               (unsigned long)c->own_sent, (unsigned long)c->forwarded,
               (unsigned long)c->hello_sent, (unsigned long)st->rx_ok,
               (unsigned long)st->rx_collision, (unsigned long)st->rx_half_duplex,
               (unsigned long)st->rx_random_loss, (unsigned long)c->dropped_dup,
               (unsigned long)c->duty_waits, (unsigned long)c->queue_full,
               (unsigned long)neighbor_count(&s->node[i].neighbors));
    }
    printf("(x = switched off at the end; collis/halfdx/loss = frames lost at this receiver)\n");
}

/* Delivery matrix: row = receiver, column = sender, % of sender's messages. */
static void print_delivery(const sim_t *s)
{
    printf("\nDelivered, %% of the sender's messages (row = receiver, column = sender)\n      ");
    for (uint8_t j = 0; j < s->count; j++) {
        printf(" %04X", (unsigned)s->node[j].node.addr);
    }
    printf("\n");
    uint32_t sum = 0, pairs = 0, worst = 1000u;
    for (uint8_t i = 0; i < s->count; i++) {
        printf("%04X  ", (unsigned)s->node[i].node.addr);
        for (uint8_t j = 0; j < s->count; j++) {
            if (i == j) {
                printf("    -");
                continue;
            }
            uint32_t p = sim_delivery_permille(s, i, j);
            printf(" %4lu", (unsigned long)((p + 5u) / 10u));
            sum += p;
            pairs++;
            if (p < worst) {
                worst = p;
            }
        }
        printf("\n");
    }
    if (pairs > 0u) {
        printf("Average %.1f %%, worst pair %.1f %%\n", sum / (10.0 * pairs), worst / 10.0);
    }
}

static void print_neighbors(const sim_t *s)
{
    printf("\nNeighbor tables (from HELLO): address RSSI link%%\n");
    for (uint8_t i = 0; i < s->count; i++) {
        printf("%04X:", (unsigned)s->node[i].node.addr);
        for (uint32_t k = 0; k < NEIGHBOR_MAX; k++) {
            const neighbor_t *n = neighbor_at(&s->node[i].neighbors, k);
            if (n != NULL) {
                printf("  %04X %d %u%%", (unsigned)n->addr, (int)n->rssi_dbm,
                       (unsigned)neighbor_link_percent(n));
            }
        }
        printf("\n");
    }
}

/* Adds random loss to every existing link. */
static void set_loss(sim_t *s, uint16_t loss)
{
    for (uint8_t i = 0; i < s->count; i++) {
        for (uint8_t j = 0; j < s->count; j++) {
            if (s->link[i][j].in_range) {
                s->link[i][j].loss_permille = loss;
            }
        }
    }
}

static mesh_app_config_t cfg;   /* node configuration for all nodes */

static int run_scenario(const char *name, uint32_t seconds, uint32_t seed, uint16_t loss)
{
    uint32_t ms = seconds * 1000u;

    if (strcmp(name, "line") == 0) {
        sim_init(&sim, 5, seed, &cfg);
        sim_topology_line(&sim);
        set_loss(&sim, loss);
        sim_run(&sim, ms);
    } else if (strcmp(name, "ring") == 0) {
        sim_init(&sim, 6, seed, &cfg);
        sim_topology_ring(&sim);
        set_loss(&sim, loss);
        sim_run(&sim, ms);
    } else if (strcmp(name, "grid") == 0) {
        sim_init(&sim, 9, seed, &cfg);
        sim_topology_grid(&sim, 3);
        set_loss(&sim, loss);
        sim_run(&sim, ms / 2u);
        printf("t = %lu s: centre node %04X switched off\n",
               (unsigned long)(ms / 2000u), (unsigned)sim.node[4].node.addr);
        sim_set_alive(&sim, 4, 0);
        sim_run(&sim, ms - ms / 2u);
    } else if (strcmp(name, "dense") == 0) {
        sim_init(&sim, 8, seed, &cfg);
        sim_topology_full(&sim);
        set_loss(&sim, loss);
        sim_run(&sim, ms);
    } else if (strcmp(name, "hidden") == 0) {
        sim_init(&sim, 3, seed, &cfg);
        sim_topology_line(&sim);
        set_loss(&sim, loss);
        sim_run(&sim, ms);
    } else {
        return 0;
    }
    return 1;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: mesh_sim <line|ring|grid|dense|hidden> [seconds] [seed] [loss_permille] [period_s] [ttl] [backoff_max_ms]\n");
        return 2;
    }
    uint32_t seconds = (argc > 2) ? (uint32_t)strtoul(argv[2], NULL, 10) : DEFAULT_SECONDS;
    uint32_t seed = (argc > 3) ? (uint32_t)strtoul(argv[3], NULL, 10) : DEFAULT_SEED;
    uint16_t loss = (argc > 4) ? (uint16_t)strtoul(argv[4], NULL, 10) : 0u;
    cfg = mesh_app_default_config();
    if (argc > 5) {
        cfg.period_ms = (uint32_t)strtoul(argv[5], NULL, 10) * 1000u;
    }
    if (argc > 6) {
        cfg.ttl = (uint8_t)strtoul(argv[6], NULL, 10);
    }
    if (argc > 7) {
        cfg.backoff_max_ms = (uint32_t)strtoul(argv[7], NULL, 10);
    }
    if (cfg.period_ms == 0u || cfg.ttl == 0u || cfg.backoff_max_ms < cfg.backoff_min_ms) {
        printf("period_s and ttl must be at least 1, backoff_max_ms at least %lu\n",
               (unsigned long)cfg.backoff_min_ms);
        return 2;
    }

    printf("Scenario %s, %lu s, seed %lu, random loss %u per mille, period %lu s, TTL %u, "
           "backoff %lu..%lu ms\n",
           argv[1], (unsigned long)seconds, (unsigned long)seed, (unsigned)loss,
           (unsigned long)(cfg.period_ms / 1000u), (unsigned)cfg.ttl,
           (unsigned long)cfg.backoff_min_ms, (unsigned long)cfg.backoff_max_ms);
    if (!run_scenario(argv[1], seconds, seed, loss)) {
        printf("unknown scenario: %s\n", argv[1]);
        return 2;
    }
    print_nodes(&sim);
    print_delivery(&sim);
    print_neighbors(&sim);
    if (sim.air_full > 0u) {
        printf("\nWARNING: %lu frames dropped by the simulator (SIM_MAX_AIR)\n",
               (unsigned long)sim.air_full);
    }
    return 0;
}
