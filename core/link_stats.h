/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#ifndef MESH_LINK_STATS_H
#define MESH_LINK_STATS_H

/* Link quality statistics for range and interference tests.
 *
 * The transmitter numbers its packets (sequence number). The receiver
 * feeds every received packet, every CRC error and periodic noise-floor
 * readings into these counters and reports a window, for example:
 *
 *   PDR 97.0% (97/100), lost 3, dup 0, CRC 1,
 *   RSSI -45 [-60..-30] dBm, SNR 9 dB, noise -118 dBm
 *
 * PDR (packet delivery ratio) = unique packets received / packets sent.
 * "Sent" is taken from the sequence numbers: last - first + 1. Gaps are
 * lost packets. No hardware dependency, so it is tested on a PC. */

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t  started;       /* at least one packet seen in this window */
    uint32_t first_seq;     /* sequence number of the first packet */
    uint32_t last_seq;      /* highest sequence number seen */
    uint32_t received;      /* unique packets received */
    uint32_t duplicates;    /* same or older sequence number again */
    uint32_t crc_errors;    /* packets heard but corrupted */
    int32_t  rssi_sum;      /* for the average */
    int16_t  rssi_min;
    int16_t  rssi_max;
    int32_t  snr_sum;
    int32_t  noise_sum;     /* noise floor readings between packets */
    uint32_t noise_samples;
} link_stats_t;

void link_stats_reset(link_stats_t *s);

/* A packet with sequence number seq arrived with a valid CRC.
 * A sequence number far below the window start means the transmitter
 * restarted: the window is reset and starts again from seq. */
void link_stats_on_packet(link_stats_t *s, uint32_t seq, int16_t rssi_dbm, int8_t snr_db);

/* A packet arrived but failed the CRC check (typical under interference). */
void link_stats_on_crc_error(link_stats_t *s);

/* A noise floor reading (RSSI with no packet on air). */
void link_stats_on_noise(link_stats_t *s, int16_t rssi_dbm);

/* Packets the transmitter sent in this window, from the sequence numbers. */
uint32_t link_stats_expected(const link_stats_t *s);

/* Packets lost (sequence numbers never received). */
uint32_t link_stats_lost(const link_stats_t *s);

/* Packet delivery ratio in tenths of a percent: 1000 = 100.0 %. */
uint32_t link_stats_pdr_permille(const link_stats_t *s);

/* Writes a one-line report (no newline) into buf; returns its length
 * like snprintf, or a negative value on error. */
int link_stats_format(const link_stats_t *s, char *buf, size_t size);

/* Reads the sequence number from a test packet "ping <number>".
 * Returns 1 on success, 0 if the payload is not a ping. */
int link_stats_parse_ping(const uint8_t *data, uint8_t len, uint32_t *seq);

#endif /* MESH_LINK_STATS_H */
