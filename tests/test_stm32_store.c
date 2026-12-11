/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */

/* Host tests for the STM32 storage code (platform/stm32/port/boot_counter.c
 * and replay_store.c). flash_port.c is replaced here by a RAM fake of the
 * last 4 KB of the STM32F103C8 flash, so the real port logic runs on a PC:
 * update from the old single-page boot counter, reboots, and the replay
 * table surviving a reboot. */
#include <stdio.h>
#include <string.h>

#include "boot_counter.h"
#include "flash_port.h"
#include "replay_store.h"

static int failures = 0;

#define CHECK(cond)                                                  \
    do {                                                             \
        if (!(cond)) {                                               \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
            failures++;                                              \
        }                                                            \
    } while (0)

/* ---------------- fake flash_port.c ---------------- */

#define AREA_WORDS ((4u * FLASH_PORT_PAGE_SIZE) / 4u)

static uint32_t area[AREA_WORDS];
static int      image_too_big;
static uint32_t erases;

static uint32_t at(uint32_t addr) { return (addr - FLASH_PORT_DATA_START) / 4u; }

static uint32_t fake_read(void *ctx, uint32_t addr)
{
    (void)ctx;
    return area[at(addr)];
}

static int fake_program(void *ctx, uint32_t addr, uint32_t value)
{
    (void)ctx;
    if (area[at(addr)] != FLASH_LOG_ERASED_WORD) {
        return -1;
    }
    area[at(addr)] = value;
    return 0;
}

static int fake_erase(void *ctx, uint32_t addr)
{
    (void)ctx;
    for (uint32_t i = 0; i < FLASH_PORT_PAGE_SIZE / 4u; i++) {
        area[at(addr) + i] = FLASH_LOG_ERASED_WORD;
    }
    erases++;
    return 0;
}

static const flash_ops_t fake_ops = { NULL, fake_read, fake_program, fake_erase };

const flash_ops_t *flash_port_ops(void)
{
    return &fake_ops;
}

int flash_port_data_area_free(void)
{
    return !image_too_big;
}

static void chip_erase(void)
{
    memset(area, 0xFF, sizeof(area));
    image_too_big = 0;
    erases = 0;
}

/* ---------------- boot counter ---------------- */

static void test_boot_counter_counts_and_survives_page_switches(void)
{
    chip_erase();
    uint32_t v = 0;
    for (uint32_t i = 1; i <= 400u; i++) {        /* several page switches */
        CHECK(boot_counter_next(&v) == BOOT_COUNTER_OK);
        CHECK(v == i);
    }
    CHECK(erases > 2u);
}

static void test_boot_counter_update_from_old_format(void)
{
    /* Old firmware: plain values 1..37 in the page at 0x0800FC00. */
    chip_erase();
    for (uint32_t i = 0; i < 37u; i++) {
        area[at(FLASH_PORT_BOOT_PAGE_B) + i] = i + 1u;
    }
    uint32_t v = 0;
    CHECK(boot_counter_next(&v) == BOOT_COUNTER_OK);
    CHECK(v == 38u);                              /* continues, no reuse */
    CHECK(boot_counter_next(&v) == BOOT_COUNTER_OK);
    CHECK(v == 39u);
    /* Still counting up after the old page is reused by the log. */
    for (uint32_t i = 0; i < 200u; i++) {
        CHECK(boot_counter_next(&v) == BOOT_COUNTER_OK);
    }
    CHECK(v == 239u);
}

static void test_boot_counter_refuses_overlap(void)
{
    chip_erase();
    image_too_big = 1;
    uint32_t v = 0;
    CHECK(boot_counter_next(&v) == BOOT_COUNTER_ERR_OVERLAP);
    CHECK(boot_counter_next(NULL) == BOOT_COUNTER_ERR_FLASH);
}

/* ---------------- replay table across a reboot ---------------- */

static void test_replay_store_reboot(void)
{
    chip_erase();
    replay_t r;
    replay_init(&r);
    uint32_t loaded = 99;
    CHECK(replay_store_load(&r, &loaded) == REPLAY_STORE_OK);
    CHECK(loaded == 0u);

    /* Many frames from 3 senders: several page switches with compaction. */
    for (uint32_t c = 1; c <= 3000u; c++) {
        uint16_t src = (uint16_t)(0x0A00u + c % 3u);
        CHECK(replay_check(&r, src, c) == REPLAY_ACCEPT);
        CHECK(replay_store_save_due(&r) == REPLAY_STORE_OK);
    }
    /* A sender heard only once at the start must survive the compactions. */
    CHECK(replay_check(&r, 0x0BBB, 5) == REPLAY_ACCEPT);
    CHECK(replay_store_save_due(&r) == REPLAY_STORE_OK);
    for (uint32_t c = 3001; c <= 6000u; c++) {
        CHECK(replay_check(&r, (uint16_t)(0x0A00u + c % 3u), c) == REPLAY_ACCEPT);
        CHECK(replay_store_save_due(&r) == REPLAY_STORE_OK);
    }

    /* Reboot. */
    replay_t after;
    replay_init(&after);
    CHECK(replay_store_load(&after, &loaded) == REPLAY_STORE_OK);
    CHECK(loaded == 4u);
    int accepted_old = 0;
    for (uint32_t c = 5900; c <= 6000u; c++) {
        if (replay_check(&after, (uint16_t)(0x0A00u + c % 3u), c) == REPLAY_ACCEPT) {
            accepted_old++;
        }
    }
    CHECK(accepted_old == 0);
    CHECK(replay_check(&after, 0x0BBB, 5) != REPLAY_ACCEPT);
    /* New frames get through again soon. */
    CHECK(replay_check(&after, 0x0A00, 6000u + 3u * REPLAY_SAVE_STEP) == REPLAY_ACCEPT);
}

int main(void)
{
    test_boot_counter_counts_and_survives_page_switches();
    test_boot_counter_update_from_old_format();
    test_boot_counter_refuses_overlap();
    test_replay_store_reboot();

    if (failures == 0) {
        printf("test_stm32_store: all tests passed\n");
        return 0;
    }
    printf("test_stm32_store: %d failure(s)\n", failures);
    return 1;
}
