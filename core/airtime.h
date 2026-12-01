/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#ifndef MESH_AIRTIME_H
#define MESH_AIRTIME_H

/* LoRa time on air, integer version of tools/lora_airtime.py
 * (Semtech SX1276 datasheet, "Time on air"). No floating point, so it is
 * cheap on a Cortex-M3 without an FPU. */

#include <stdint.h>

typedef struct {
    uint8_t  sf;               /* spreading factor 6..12 */
    uint32_t bw_hz;            /* bandwidth, e.g. 125000 */
    uint8_t  cr;               /* coding rate 1..4 = 4/5..4/8 */
    uint16_t preamble;         /* preamble symbols, usually 8 */
    uint8_t  crc_on;           /* hardware payload CRC */
    uint8_t  implicit_header;  /* 0 = explicit header (our default) */
} lora_params_t;

/* Our radio settings: SF7, BW 125 kHz, CR 4/5, preamble 8, CRC on. */
lora_params_t lora_params_default(void);

/* Time on air of one packet with payload_len bytes, in microseconds.
 * LowDataRateOptimize is switched on automatically when a symbol is
 * longer than 16 ms, as the driver does. Returns 0 for invalid params. */
uint32_t lora_airtime_us(uint8_t payload_len, const lora_params_t *p);

#endif /* MESH_AIRTIME_H */
