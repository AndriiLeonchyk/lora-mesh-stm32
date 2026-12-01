/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#include "airtime.h"

#include <stddef.h>

lora_params_t lora_params_default(void)
{
    lora_params_t p;
    p.sf = 7;
    p.bw_hz = 125000u;
    p.cr = 1;
    p.preamble = 8;
    p.crc_on = 1;
    p.implicit_header = 0;
    return p;
}

uint32_t lora_airtime_us(uint8_t payload_len, const lora_params_t *p)
{
    if (p == NULL || p->sf < 6 || p->sf > 12 || p->cr < 1 || p->cr > 4 || p->bw_hz == 0) {
        return 0;
    }
    const uint64_t sym_scale = (uint64_t)1u << p->sf;        /* 2^SF */

    /* Low data rate optimize when T_sym = 2^SF / BW > 16 ms. */
    const int de = (sym_scale * 1000000u > (uint64_t)16000u * p->bw_hz) ? 1 : 0;
    const int ih = p->implicit_header ? 1 : 0;
    const int crc = p->crc_on ? 1 : 0;

    /* n_payload = 8 + max(ceil((8PL - 4SF + 28 + 16CRC - 20IH) / (4(SF - 2DE))) * (CR + 4), 0) */
    const int32_t num = 8 * (int32_t)payload_len - 4 * (int32_t)p->sf + 28 + 16 * crc - 20 * ih;
    const int32_t den = 4 * ((int32_t)p->sf - 2 * de);
    int32_t n_payload = 8;
    if (num > 0) {
        n_payload += ((num + den - 1) / den) * ((int32_t)p->cr + 4);
    }

    /* Preamble lasts (preamble + 4.25) symbols. Count in quarter symbols
     * to stay in integers: 4 * (preamble + 4.25 + n_payload). */
    const uint64_t quarter_symbols = 4u * (uint64_t)p->preamble + 17u + 4u * (uint64_t)n_payload;

    /* t = quarter_symbols / 4 * 2^SF / BW seconds, rounded to microseconds. */
    const uint64_t den_us = 4u * (uint64_t)p->bw_hz;
    return (uint32_t)((quarter_symbols * sym_scale * 1000000u + den_us / 2u) / den_us);
}
