/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#ifndef MESH_DUTY_CYCLE_H
#define MESH_DUTY_CYCLE_H

/* Duty-cycle limiter (token bucket).
 *
 * In the 868.0-868.6 MHz sub-band a device may transmit at most 1 % of
 * the time. The limiter keeps an airtime budget: it grows by 1 % of the
 * elapsed time (10 us of airtime per 1 ms) up to a cap, and every packet
 * spends its time on air. A packet is sent only if the budget covers it,
 * so over any long period the node stays at or below 1 %. */

#include <stdint.h>

typedef struct {
    uint32_t budget_us;   /* airtime that may be spent now */
    uint32_t cap_us;      /* maximum stored budget (limits bursts) */
    uint32_t last_ms;     /* time of the last update */
    uint16_t permille;    /* allowed share of time, 10 = 1 % */
} duty_cycle_t;

/* Starts with a full budget, so the first packets can go out at once. */
void duty_cycle_init(duty_cycle_t *d, uint16_t permille, uint32_t cap_us, uint32_t now_ms);

/* Adds the budget earned since the last call. Handles tick wrap-around. */
void duty_cycle_update(duty_cycle_t *d, uint32_t now_ms);

/* If the budget covers airtime_us, spends it and returns 1; else 0. */
int duty_cycle_try_consume(duty_cycle_t *d, uint32_t now_ms, uint32_t airtime_us);

/* Milliseconds to wait until airtime_us is affordable (0 = now). */
uint32_t duty_cycle_wait_ms(const duty_cycle_t *d, uint32_t airtime_us);

#endif /* MESH_DUTY_CYCLE_H */
