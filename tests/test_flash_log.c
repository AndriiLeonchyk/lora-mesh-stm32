/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */

/* Host tests for core/flash_log.c: a two-page record log that must keep
 * the newest saved data whatever flash operation the power is lost at.
 *
 * The flash is a RAM fake with the rules of real NOR flash: erase sets a
 * whole page to 0xFF, programming can only clear bits, and a power cut
 * leaves the interrupted operation half done. */
#include <stdio.h>
#include <string.h>

#include "flash_log.h"

static int failures = 0;

#define CHECK(cond)                                                  \
    do {                                                             \
        if (!(cond)) {                                               \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
            failures++;                                              \
        }                                                            \
    } while (0)

/* ---------------- fake flash ---------------- */

#define PAGE_SIZE   256u                 /* small pages: many switches per test */
#define PAGE_A      0x1000u
#define PAGE_B      0x1100u
#define FLASH_BASE  PAGE_A
#define FLASH_WORDS ((2u * PAGE_SIZE) / 4u)

typedef struct {
    uint32_t word[FLASH_WORDS];
    long     ops_left;        /* < 0: no power cut planned */
    int      dead;            /* power is off: every operation fails */
    long     ops_done;
} fake_flash_t;

static uint32_t idx(uint32_t addr) { return (addr - FLASH_BASE) / 4u; }

/* Returns 1 if the power goes off during this operation. */
static int power_cut_now(fake_flash_t *f)
{
    f->ops_done++;
    if (f->ops_left < 0) {
        return 0;
    }
    if (f->ops_left == 0) {
        f->dead = 1;
        return 1;
    }
    f->ops_left--;
    return 0;
}

static uint32_t fake_read(void *ctx, uint32_t addr)
{
    fake_flash_t *f = ctx;
    return f->word[idx(addr)];
}

static int fake_program(void *ctx, uint32_t addr, uint32_t value)
{
    fake_flash_t *f = ctx;
    if (f->dead) {
        return -1;
    }
    if (f->word[idx(addr)] != 0xFFFFFFFFu) {
        return -1;                       /* like the STM32: no overwrite */
    }
    if (power_cut_now(f)) {
        /* STM32F1 programs 16 bits at a time: only the low half made it. */
        f->word[idx(addr)] = value | 0xFFFF0000u;
        return -1;
    }
    f->word[idx(addr)] = value;
    return 0;
}

static int fake_erase(void *ctx, uint32_t addr)
{
    fake_flash_t *f = ctx;
    if (f->dead) {
        return -1;
    }
    uint32_t first = idx(addr), n = PAGE_SIZE / 4u;
    if (power_cut_now(f)) {
        for (uint32_t i = 0; i < n / 2u; i++) {
            f->word[first + i] = 0xFFFFFFFFu;    /* only half erased */
        }
        return -1;
    }
    for (uint32_t i = 0; i < n; i++) {
        f->word[first + i] = 0xFFFFFFFFu;
    }
    return 0;
}

static fake_flash_t flash;
static const flash_ops_t ops = { &flash, fake_read, fake_program, fake_erase };

static void flash_reset(void)
{
    memset(flash.word, 0xFF, sizeof(flash.word));
    flash.ops_left = -1;
    flash.dead = 0;
    flash.ops_done = 0;
}

/* Power comes back on (a "reboot"): no more cuts planned. */
static void power_on(void)
{
    flash.dead = 0;
    flash.ops_left = -1;
}

/* ---------------- a single counter (like the boot counter) ---------------- */

static void max_visit(void *user, uint32_t seq, const uint32_t *data)
{
    (void)seq;
    uint32_t *max = user;
    if (data[0] > *max) {
        *max = data[0];
    }
}

static uint32_t counter_read(flash_log_t *log)
{
    uint32_t max = 0;
    flash_log_visit(log, max_visit, &max);
    return max;
}

/* One boot: read the counter, store counter + 1. Returns the new value if
 * it was stored, 0 if not (then the caller must not use it). */
static uint32_t counter_boot(void)
{
    flash_log_t log;
    if (flash_log_mount(&log, &ops, PAGE_A, PAGE_B, PAGE_SIZE, 1, NULL, NULL) != FLASH_LOG_OK) {
        return 0;
    }
    uint32_t next = counter_read(&log) + 1u;
    return (flash_log_append(&log, &next) == FLASH_LOG_OK) ? next : 0u;
}

static void test_counter_basic(void)
{
    flash_reset();
    flash_log_t log;
    CHECK(flash_log_mount(&log, &ops, PAGE_A, PAGE_B, PAGE_SIZE, 1, NULL, NULL) == FLASH_LOG_OK);
    CHECK(flash_log_is_blank(&log));
    CHECK(flash_log_slots_per_page(&log) == (PAGE_SIZE / 4u) / 3u);

    /* Enough boots to switch pages several times. */
    for (uint32_t i = 1; i <= 100u; i++) {
        CHECK(counter_boot() == i);
    }
    CHECK(flash_log_mount(&log, &ops, PAGE_A, PAGE_B, PAGE_SIZE, 1, NULL, NULL) == FLASH_LOG_OK);
    CHECK(!flash_log_is_blank(&log));
    CHECK(counter_read(&log) == 100u);
}

/* The edge case from the code review: the power goes off between "erase
 * the page" and "write the new value". With one page the counter fell
 * back to 0 and nonces repeated. Here a cut at EVERY flash operation of
 * 100 boots is tried. After the power comes back:
 *   - the counter never goes below the last value that was confirmed
 *     stored (and possibly used for encryption);
 *   - the next boots give new, never used values. */
static void test_counter_power_cut_anywhere(void)
{
    /* Count the flash operations of a clean run. */
    flash_reset();
    for (uint32_t i = 0; i < 100u; i++) {
        (void)counter_boot();
    }
    long total_ops = flash.ops_done;
    CHECK(total_ops > 100);

    int bad = 0;
    for (long cut = 0; cut < total_ops; cut++) {
        flash_reset();
        flash.ops_left = cut;
        uint32_t confirmed = 0;          /* last value reported as stored */
        for (uint32_t i = 0; i < 100u && !flash.dead; i++) {
            uint32_t v = counter_boot();
            if (v != 0u) {
                confirmed = v;
            }
        }
        power_on();

        /* After the cut: the next values are all above anything used. */
        uint32_t prev = confirmed;
        for (uint32_t i = 0; i < 5u; i++) {
            uint32_t v = counter_boot();
            if (v <= prev) {
                bad++;
            }
            prev = v;
        }
    }
    CHECK(bad == 0);
}

/* ---------------- key/value state with compaction (like replay) ---------------- */

#define KEYS 4u

typedef struct {
    uint32_t value[KEYS];      /* the state kept in RAM */
} kv_state_t;

static int kv_compact(void *user, flash_log_t *log)
{
    kv_state_t *s = user;
    for (uint32_t k = 0; k < KEYS; k++) {
        if (s->value[k] == 0u) {
            continue;
        }
        uint32_t rec[2] = { k, s->value[k] };
        int rc = flash_log_append(log, rec);
        if (rc != FLASH_LOG_OK) {
            return rc;
        }
    }
    return FLASH_LOG_OK;
}

static void kv_visit(void *user, uint32_t seq, const uint32_t *data)
{
    (void)seq;
    kv_state_t *s = user;
    if (data[0] < KEYS && data[1] > s->value[data[0]]) {
        s->value[data[0]] = data[1];
    }
}

static void test_kv_compaction_power_cut_anywhere(void)
{
    /* Without compaction, a key written only once (key 3) would be lost
     * when its page is erased. */
    kv_state_t state;
    flash_log_t log;

    flash_reset();
    memset(&state, 0, sizeof(state));
    CHECK(flash_log_mount(&log, &ops, PAGE_A, PAGE_B, PAGE_SIZE, 2, kv_compact, &state) == FLASH_LOG_OK);
    uint32_t rec[2] = { 3u, 777u };
    state.value[3] = 777u;
    CHECK(flash_log_append(&log, rec) == FLASH_LOG_OK);
    for (uint32_t i = 1; i <= 200u; i++) {
        uint32_t k = i % 3u;
        state.value[k] = i;
        rec[0] = k;
        rec[1] = i;
        CHECK(flash_log_append(&log, rec) == FLASH_LOG_OK);
    }
    long total_ops = flash.ops_done;

    kv_state_t loaded;
    memset(&loaded, 0, sizeof(loaded));
    CHECK(flash_log_mount(&log, &ops, PAGE_A, PAGE_B, PAGE_SIZE, 2, kv_compact, &loaded) == FLASH_LOG_OK);
    flash_log_visit(&log, kv_visit, &loaded);
    CHECK(loaded.value[3] == 777u);
    CHECK(memcmp(&loaded, &state, sizeof(state)) == 0);

    /* Same run with a power cut at every operation. */
    int lost = 0;
    for (long cut = 0; cut < total_ops; cut++) {
        flash_reset();
        kv_state_t ram, confirmed;
        memset(&ram, 0, sizeof(ram));
        memset(&confirmed, 0, sizeof(confirmed));
        flash.ops_left = cut;
        flash_log_mount(&log, &ops, PAGE_A, PAGE_B, PAGE_SIZE, 2, kv_compact, &ram);
        ram.value[3] = 777u;
        rec[0] = 3u;
        rec[1] = 777u;
        if (flash_log_append(&log, rec) == FLASH_LOG_OK) {
            confirmed.value[3] = 777u;
        }
        for (uint32_t i = 1; i <= 200u && !flash.dead; i++) {
            uint32_t k = i % 3u;
            ram.value[k] = i;
            rec[0] = k;
            rec[1] = i;
            if (flash_log_append(&log, rec) == FLASH_LOG_OK) {
                confirmed.value[k] = i;
            }
        }
        power_on();

        kv_state_t after;
        memset(&after, 0, sizeof(after));
        flash_log_mount(&log, &ops, PAGE_A, PAGE_B, PAGE_SIZE, 2, kv_compact, &after);
        flash_log_visit(&log, kv_visit, &after);
        for (uint32_t k = 0; k < KEYS; k++) {
            if (after.value[k] < confirmed.value[k]) {
                lost++;
            }
        }
        /* And the log keeps working after the reboot. */
        after.value[0] += 1000u;
        rec[0] = 0;
        rec[1] = after.value[0];
        for (uint32_t i = 0; i < 2u * flash_log_slots_per_page(&log); i++) {
            if (flash_log_append(&log, rec) != FLASH_LOG_OK) {
                lost++;
                break;
            }
        }
    }
    CHECK(lost == 0);
}

static void test_bad_args(void)
{
    flash_log_t log;
    uint32_t v = 1;
    CHECK(flash_log_mount(NULL, &ops, PAGE_A, PAGE_B, PAGE_SIZE, 1, NULL, NULL) == FLASH_LOG_ERR_ARGS);
    CHECK(flash_log_mount(&log, NULL, PAGE_A, PAGE_B, PAGE_SIZE, 1, NULL, NULL) == FLASH_LOG_ERR_ARGS);
    CHECK(flash_log_mount(&log, &ops, PAGE_A, PAGE_A, PAGE_SIZE, 1, NULL, NULL) == FLASH_LOG_ERR_ARGS);
    CHECK(flash_log_mount(&log, &ops, PAGE_A, PAGE_B, PAGE_SIZE, 0, NULL, NULL) == FLASH_LOG_ERR_ARGS);
    CHECK(flash_log_mount(&log, &ops, PAGE_A, PAGE_B, PAGE_SIZE, FLASH_LOG_MAX_DATA_WORDS + 1u, NULL, NULL) == FLASH_LOG_ERR_ARGS);
    CHECK(flash_log_mount(&log, &ops, PAGE_A, PAGE_B, 8u, 1, NULL, NULL) == FLASH_LOG_ERR_ARGS);
    CHECK(flash_log_append(NULL, &v) == FLASH_LOG_ERR_ARGS);
}

/* A compaction that does not fit into one page is reported, not looped. */
static int too_big_compact(void *user, flash_log_t *log)
{
    (void)user;
    uint32_t rec = 42;
    for (;;) {
        int rc = flash_log_append(log, &rec);
        if (rc != FLASH_LOG_OK) {
            return rc;
        }
    }
}

static void test_compaction_too_big(void)
{
    flash_reset();
    flash_log_t log;
    CHECK(flash_log_mount(&log, &ops, PAGE_A, PAGE_B, PAGE_SIZE, 1, too_big_compact, NULL) == FLASH_LOG_OK);
    uint32_t v = 1;
    int rc = FLASH_LOG_OK;
    for (uint32_t i = 0; i < 100u && rc == FLASH_LOG_OK; i++) {
        rc = flash_log_append(&log, &v);
    }
    CHECK(rc == FLASH_LOG_ERR_FULL);
}

int main(void)
{
    test_counter_basic();
    test_counter_power_cut_anywhere();
    test_kv_compaction_power_cut_anywhere();
    test_bad_args();
    test_compaction_too_big();

    if (failures == 0) {
        printf("test_flash_log: all tests passed\n");
        return 0;
    }
    printf("test_flash_log: %d failure(s)\n", failures);
    return 1;
}
