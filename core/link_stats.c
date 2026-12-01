/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#include "link_stats.h"

#include <stdio.h>
#include <string.h>

/* A sequence number this far below the window start means the
 * transmitter rebooted and started counting again. */
#define LINK_STATS_RESTART_GAP 1000u

void link_stats_reset(link_stats_t *s)
{
    if (s == NULL) {
        return;
    }
    memset(s, 0, sizeof(*s));
}

void link_stats_on_packet(link_stats_t *s, uint32_t seq, int16_t rssi_dbm, int8_t snr_db)
{
    if (s == NULL) {
        return;
    }
    if (s->started && seq < s->first_seq) {
        if (s->first_seq - seq >= LINK_STATS_RESTART_GAP || seq == 0) {
            link_stats_reset(s);          /* transmitter restarted */
        } else {
            s->duplicates++;              /* older than the window: ignore */
            return;
        }
    }

    if (!s->started) {
        s->started = 1;
        s->first_seq = seq;
        s->last_seq = seq;
        s->rssi_min = rssi_dbm;
        s->rssi_max = rssi_dbm;
    } else if (seq <= s->last_seq) {
        /* Seen before (ping packets never arrive out of order). */
        s->duplicates++;
        return;
    } else {
        s->last_seq = seq;
    }

    s->received++;
    s->rssi_sum += rssi_dbm;
    s->snr_sum += snr_db;
    if (rssi_dbm < s->rssi_min) s->rssi_min = rssi_dbm;
    if (rssi_dbm > s->rssi_max) s->rssi_max = rssi_dbm;
}

void link_stats_on_crc_error(link_stats_t *s)
{
    if (s != NULL) {
        s->crc_errors++;
    }
}

void link_stats_on_noise(link_stats_t *s, int16_t rssi_dbm)
{
    if (s != NULL) {
        s->noise_sum += rssi_dbm;
        s->noise_samples++;
    }
}

uint32_t link_stats_expected(const link_stats_t *s)
{
    if (s == NULL || !s->started) {
        return 0;
    }
    return s->last_seq - s->first_seq + 1u;
}

uint32_t link_stats_lost(const link_stats_t *s)
{
    uint32_t expected = link_stats_expected(s);
    return (s != NULL && expected > s->received) ? expected - s->received : 0;
}

uint32_t link_stats_pdr_permille(const link_stats_t *s)
{
    uint32_t expected = link_stats_expected(s);
    if (expected == 0) {
        return 0;
    }
    return (uint32_t)(((uint64_t)s->received * 1000u + expected / 2u) / expected);
}

/* Integer average, rounded to nearest (works for negative sums too). */
static long average(int32_t sum, uint32_t count)
{
    if (count == 0) {
        return 0;
    }
    long half = (long)(count / 2u);
    return (sum >= 0) ? ((long)sum + half) / (long)count
                      : ((long)sum - half) / (long)count;
}

int link_stats_format(const link_stats_t *s, char *buf, size_t size)
{
    if (s == NULL || buf == NULL || size == 0) {
        return -1;
    }
    uint32_t pdr = link_stats_pdr_permille(s);
    int n = snprintf(buf, size,
                     "PDR %lu.%lu%% (%lu/%lu), lost %lu, dup %lu, CRC %lu",
                     (unsigned long)(pdr / 10u), (unsigned long)(pdr % 10u),
                     (unsigned long)s->received, (unsigned long)link_stats_expected(s),
                     (unsigned long)link_stats_lost(s), (unsigned long)s->duplicates,
                     (unsigned long)s->crc_errors);
    if (n < 0 || (size_t)n >= size) {
        return n;
    }
    int m = 0;
    if (s->received > 0) {
        m = snprintf(buf + n, size - (size_t)n, ", RSSI %ld [%d..%d] dBm, SNR %ld dB",
                     average(s->rssi_sum, s->received), (int)s->rssi_min,
                     (int)s->rssi_max, average(s->snr_sum, s->received));
        if (m < 0 || (size_t)(n + m) >= size) {
            return (m < 0) ? m : n + m;
        }
        n += m;
    }
    if (s->noise_samples > 0) {
        m = snprintf(buf + n, size - (size_t)n, ", noise %ld dBm",
                     average(s->noise_sum, s->noise_samples));
        if (m < 0) {
            return m;
        }
        n += m;
    }
    return n;
}

int link_stats_parse_ping(const uint8_t *data, uint8_t len, uint32_t *seq)
{
    static const char prefix[] = "ping ";
    const size_t plen = sizeof(prefix) - 1u;

    if (data == NULL || seq == NULL || len <= plen ||
        memcmp(data, prefix, plen) != 0) {
        return 0;
    }
    uint32_t value = 0;
    for (size_t i = plen; i < len; i++) {
        if (data[i] < '0' || data[i] > '9') {
            return 0;
        }
        uint32_t digit = (uint32_t)(data[i] - '0');
        if (value > (UINT32_MAX - digit) / 10u) {
            return 0;                     /* would overflow */
        }
        value = value * 10u + digit;
    }
    *seq = value;
    return 1;
}
