/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#include "duty_cycle.h"

#include <stddef.h>

void duty_cycle_init(duty_cycle_t *d, uint16_t permille, uint32_t cap_us, uint32_t now_ms)
{
    if (d == NULL) {
        return;
    }
    d->permille = permille;
    d->cap_us = cap_us;
    d->budget_us = cap_us;
    d->last_ms = now_ms;
}

void duty_cycle_update(duty_cycle_t *d, uint32_t now_ms)
{
    if (d == NULL) {
        return;
    }
    uint32_t elapsed_ms = now_ms - d->last_ms;    /* unsigned: wrap-around safe */
    d->last_ms = now_ms;

    /* permille of 1 ms = permille microseconds (10 per ms for 1 %). */
    uint64_t budget = (uint64_t)d->budget_us + (uint64_t)elapsed_ms * d->permille;
    d->budget_us = (budget > d->cap_us) ? d->cap_us : (uint32_t)budget;
}

int duty_cycle_try_consume(duty_cycle_t *d, uint32_t now_ms, uint32_t airtime_us)
{
    if (d == NULL) {
        return 0;
    }
    duty_cycle_update(d, now_ms);
    if (d->budget_us < airtime_us) {
        return 0;
    }
    d->budget_us -= airtime_us;
    return 1;
}

uint32_t duty_cycle_wait_ms(const duty_cycle_t *d, uint32_t airtime_us)
{
    if (d == NULL || d->budget_us >= airtime_us) {
        return 0;
    }
    if (d->permille == 0 || airtime_us > d->cap_us) {
        return UINT32_MAX;                            /* can never be sent */
    }
    uint32_t missing = airtime_us - d->budget_us;
    return (missing + d->permille - 1u) / d->permille;
}
