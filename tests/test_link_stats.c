/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
/* Host tests for link quality statistics (PDR, losses, RSSI/SNR, noise). */
#include <stdio.h>
#include <string.h>

#include "link_stats.h"

static int failures = 0;

#define CHECK(cond)                                                  \
    do {                                                             \
        if (!(cond)) {                                               \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
            failures++;                                              \
        }                                                            \
    } while (0)

static void test_empty(void)
{
    link_stats_t s;
    link_stats_reset(&s);
    CHECK(link_stats_expected(&s) == 0);
    CHECK(link_stats_lost(&s) == 0);
    CHECK(link_stats_pdr_permille(&s) == 0);

    char buf[128];
    CHECK(link_stats_format(&s, buf, sizeof(buf)) > 0);
    CHECK(strcmp(buf, "PDR 0.0% (0/0), lost 0, dup 0, CRC 0") == 0);
}

static void test_all_delivered(void)
{
    link_stats_t s;
    link_stats_reset(&s);
    /* The receiver joins late: the first packet it hears is ping 41. */
    for (uint32_t seq = 41; seq <= 140; seq++) {
        link_stats_on_packet(&s, seq, -30, 9);
    }
    CHECK(link_stats_expected(&s) == 100);
    CHECK(s.received == 100);
    CHECK(link_stats_lost(&s) == 0);
    CHECK(link_stats_pdr_permille(&s) == 1000);
}

static void test_losses_from_gaps(void)
{
    link_stats_t s;
    link_stats_reset(&s);
    /* 0..99 sent, every 10th lost (10 losses), never 0 or 99. */
    for (uint32_t seq = 0; seq < 100; seq++) {
        if (seq % 10 == 5) {
            continue;
        }
        link_stats_on_packet(&s, seq, -50, 5);
    }
    CHECK(link_stats_expected(&s) == 100);
    CHECK(s.received == 90);
    CHECK(link_stats_lost(&s) == 10);
    CHECK(link_stats_pdr_permille(&s) == 900);
}

static void test_pdr_rounding(void)
{
    link_stats_t s;
    link_stats_reset(&s);
    /* 2 of 3 received: 66.666 % -> 66.7 %. */
    link_stats_on_packet(&s, 1, -40, 8);
    link_stats_on_packet(&s, 3, -40, 8);
    CHECK(link_stats_expected(&s) == 3);
    CHECK(link_stats_pdr_permille(&s) == 667);
}

static void test_duplicates_not_counted(void)
{
    link_stats_t s;
    link_stats_reset(&s);
    link_stats_on_packet(&s, 10, -40, 8);
    link_stats_on_packet(&s, 11, -40, 8);
    link_stats_on_packet(&s, 11, -40, 8);    /* same packet again */
    link_stats_on_packet(&s, 12, -40, 8);
    CHECK(s.received == 3);
    CHECK(s.duplicates == 1);
    CHECK(link_stats_pdr_permille(&s) == 1000);
}

static void test_transmitter_restart(void)
{
    link_stats_t s;
    link_stats_reset(&s);
    for (uint32_t seq = 5000; seq < 5010; seq++) {
        link_stats_on_packet(&s, seq, -40, 8);
    }
    /* Transmitter rebooted: counting starts again from 0. */
    link_stats_on_packet(&s, 0, -42, 7);
    link_stats_on_packet(&s, 1, -42, 7);
    CHECK(s.first_seq == 0);
    CHECK(link_stats_expected(&s) == 2);
    CHECK(s.received == 2);
    CHECK(s.duplicates == 0);
}

static void test_signal_and_noise_figures(void)
{
    link_stats_t s;
    link_stats_reset(&s);
    link_stats_on_packet(&s, 1, -30, 10);
    link_stats_on_packet(&s, 2, -60, 6);
    link_stats_on_packet(&s, 4, -45, 8);     /* 3 lost */
    link_stats_on_crc_error(&s);
    link_stats_on_noise(&s, -120);
    link_stats_on_noise(&s, -116);

    CHECK(s.rssi_min == -60 && s.rssi_max == -30);

    char buf[160];
    int n = link_stats_format(&s, buf, sizeof(buf));
    CHECK(n > 0 && (size_t)n == strlen(buf));
    CHECK(strcmp(buf, "PDR 75.0% (3/4), lost 1, dup 0, CRC 1, "
                      "RSSI -45 [-60..-30] dBm, SNR 8 dB, noise -118 dBm") == 0);
}

static void test_format_small_buffer(void)
{
    link_stats_t s;
    link_stats_reset(&s);
    link_stats_on_packet(&s, 1, -30, 10);
    char buf[16];
    int n = link_stats_format(&s, buf, sizeof(buf));
    CHECK(n >= (int)sizeof(buf));            /* truncated, like snprintf */
    CHECK(buf[sizeof(buf) - 1] == '\0');
    CHECK(link_stats_format(&s, NULL, 10) < 0);
    CHECK(link_stats_format(NULL, buf, sizeof(buf)) < 0);
}

static void test_parse_ping(void)
{
    uint32_t seq = 0;
    const char *ok = "ping 41";
    CHECK(link_stats_parse_ping((const uint8_t *)ok, (uint8_t)strlen(ok), &seq) == 1);
    CHECK(seq == 41);

    const char *big = "ping 4294967295";
    CHECK(link_stats_parse_ping((const uint8_t *)big, (uint8_t)strlen(big), &seq) == 1);
    CHECK(seq == 4294967295u);

    const char *bad[] = { "ping ", "ping x1", "pong 5", "ping 12a", "ping 4294967296", "" };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        seq = 7;
        CHECK(link_stats_parse_ping((const uint8_t *)bad[i], (uint8_t)strlen(bad[i]), &seq) == 0);
        CHECK(seq == 7);                      /* untouched on failure */
    }
    CHECK(link_stats_parse_ping(NULL, 5, &seq) == 0);
}

int main(void)
{
    test_empty();
    test_all_delivered();
    test_losses_from_gaps();
    test_pdr_rounding();
    test_duplicates_not_counted();
    test_transmitter_restart();
    test_signal_and_noise_figures();
    test_format_small_buffer();
    test_parse_ping();

    if (failures == 0) {
        printf("test_link_stats: all tests passed\n");
        return 0;
    }
    printf("test_link_stats: %d failure(s)\n", failures);
    return 1;
}
