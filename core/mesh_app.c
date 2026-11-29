#include "mesh_app.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

/* "a is at or after b" for millisecond ticks that wrap around. */
static int time_reached(uint32_t now_ms, uint32_t when_ms)
{
    return (int32_t)(now_ms - when_ms) >= 0;
}

/* xorshift32: small, fast pseudo-random numbers for backoff and jitter. */
static uint32_t next_random(mesh_app_t *app)
{
    uint32_t x = app->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    app->rng = x;
    return x;
}

mesh_app_config_t mesh_app_default_config(void)
{
    mesh_app_config_t c;
    c.period_ms = 10000u;
    c.jitter_ms = 2000u;
    c.backoff_min_ms = 50u;
    c.backoff_max_ms = 300u;
    c.ttl = MESH_APP_DEFAULT_TTL;
    c.duty_permille = 10u;          /* 1 % */
    c.duty_cap_us = 2000000u;       /* at most 2 s of airtime in one burst */
    c.radio = lora_params_default();
    return c;
}

void mesh_app_init(mesh_app_t *app, uint16_t addr, uint32_t seed,
                   const mesh_app_config_t *cfg, uint32_t now_ms)
{
    if (app == NULL) {
        return;
    }
    memset(app, 0, sizeof(*app));
    app->cfg = (cfg != NULL) ? *cfg : mesh_app_default_config();
    app->rng = (seed != 0u) ? seed : 0x9E3779B9u;   /* xorshift must not be 0 */

    /* A random first msg_id, so that neighbors do not take our messages
     * after a reboot for duplicates of the old ones. */
    mesh_node_init(&app->node, addr, (uint16_t)next_random(app));
    duty_cycle_init(&app->duty, app->cfg.duty_permille, app->cfg.duty_cap_us, now_ms);

    /* First own message soon after start (1 s + jitter). */
    app->next_own_ms = now_ms + 1000u + next_random(app) % (app->cfg.jitter_ms + 1u);
}

static mesh_app_slot_t *free_slot(mesh_app_t *app)
{
    for (uint32_t i = 0; i < MESH_APP_QUEUE_SIZE; i++) {
        if (!app->queue[i].used) {
            return &app->queue[i];
        }
    }
    return NULL;
}

mesh_app_rx_result_t mesh_app_on_frame(mesh_app_t *app, const uint8_t *frame,
                                       uint8_t len, uint32_t now_ms,
                                       mesh_app_rx_t *out)
{
    mesh_app_rx_t local;
    mesh_app_rx_t *r = (out != NULL) ? out : &local;
    memset(r, 0, sizeof(*r));
    r->result = MESH_APP_RX_INVALID;

    if (app == NULL || frame == NULL) {
        r->parse_status = MESH_ERR_ARGS;
        return r->result;
    }

    r->parse_status = mesh_packet_parse(frame, len, &r->pkt);
    if (r->parse_status != MESH_OK) {
        app->cnt.rx_invalid++;
        return r->result;
    }
    app->cnt.rx_frames++;

    mesh_packet_t fwd;
    r->actions = mesh_node_handle_rx(&app->node, &r->pkt, &fwd, &r->reason);

    if (r->actions == MESH_ACTION_DROP) {
        switch (r->reason) {
        case MESH_DROP_OWN:         app->cnt.dropped_own++; break;
        case MESH_DROP_DUPLICATE:   app->cnt.dropped_dup++; break;
        case MESH_DROP_TTL_EXPIRED: app->cnt.dropped_ttl++; break;
        default:                    break;
        }
        r->result = MESH_APP_RX_DROPPED;
        return r->result;
    }

    if (r->actions & MESH_ACTION_DELIVER) {
        app->cnt.delivered++;
    }
    if (r->actions & MESH_ACTION_FORWARD) {
        mesh_app_slot_t *slot = free_slot(app);
        int n = (slot != NULL) ? mesh_packet_serialize(&fwd, slot->frame, sizeof(slot->frame)) : -1;
        if (slot != NULL && n > 0) {
            slot->used = 1;
            slot->len = (uint8_t)n;
            slot->due_ms = now_ms + mesh_backoff_ms(next_random(app),
                                                    app->cfg.backoff_min_ms,
                                                    app->cfg.backoff_max_ms);
            r->queued = 1;
        } else {
            app->cnt.queue_full++;
        }
    }
    r->result = MESH_APP_RX_HANDLED;
    return r->result;
}

/* Spends duty-cycle budget for a frame of len bytes; counts a wait once. */
static int duty_allows(mesh_app_t *app, uint32_t now_ms, uint8_t len)
{
    uint32_t airtime = lora_airtime_us(len, &app->cfg.radio);
    if (duty_cycle_try_consume(&app->duty, now_ms, airtime)) {
        app->duty_waiting = 0;
        return 1;
    }
    if (!app->duty_waiting) {
        app->duty_waiting = 1;
        app->cnt.duty_waits++;
    }
    return 0;
}

int mesh_app_poll(mesh_app_t *app, uint32_t now_ms, uint8_t *frame,
                  uint8_t *len, mesh_app_tx_kind_t *kind)
{
    if (app == NULL || frame == NULL || len == NULL || kind == NULL) {
        return 0;
    }

    /* 1. Forwards first: the earliest one that is due. */
    mesh_app_slot_t *best = NULL;
    for (uint32_t i = 0; i < MESH_APP_QUEUE_SIZE; i++) {
        mesh_app_slot_t *s = &app->queue[i];
        if (s->used && time_reached(now_ms, s->due_ms) &&
            (best == NULL || (int32_t)(s->due_ms - best->due_ms) < 0)) {
            best = s;
        }
    }
    if (best != NULL) {
        if (!duty_allows(app, now_ms, best->len)) {
            return 0;
        }
        memcpy(frame, best->frame, best->len);
        *len = best->len;
        *kind = MESH_APP_TX_FORWARD;
        best->used = 0;
        app->cnt.forwarded++;
        return 1;
    }

    /* 2. Our own periodic message. */
    if (!time_reached(now_ms, app->next_own_ms)) {
        return 0;
    }
    char text[24];
    int tlen = snprintf(text, sizeof(text), "msg %lu", (unsigned long)app->own_counter);
    if (tlen <= 0) {
        return 0;
    }
    uint8_t frame_len = (uint8_t)(MESH_HEADER_SIZE + (uint32_t)tlen + MESH_CRC_SIZE);
    if (!duty_allows(app, now_ms, frame_len)) {
        return 0;                          /* try again on a later poll */
    }

    mesh_packet_t pkt;
    if (mesh_node_build(&app->node, &pkt, MESH_TYPE_DATA, MESH_ADDR_BROADCAST,
                        app->cfg.ttl, (const uint8_t *)text, (uint8_t)tlen) != MESH_OK) {
        return 0;
    }
    int n = mesh_packet_serialize(&pkt, frame, MESH_MAX_FRAME_SIZE);
    if (n <= 0) {
        return 0;
    }
    *len = (uint8_t)n;
    *kind = MESH_APP_TX_OWN;
    app->own_counter++;
    app->cnt.own_sent++;
    app->next_own_ms = now_ms + app->cfg.period_ms +
                       next_random(app) % (app->cfg.jitter_ms + 1u);
    return 1;
}

uint32_t mesh_app_queued(const mesh_app_t *app)
{
    uint32_t n = 0;
    if (app != NULL) {
        for (uint32_t i = 0; i < MESH_APP_QUEUE_SIZE; i++) {
            n += app->queue[i].used ? 1u : 0u;
        }
    }
    return n;
}

uint16_t mesh_app_addr_from_uid(uint32_t w0, uint32_t w1, uint32_t w2)
{
    /* Mix all 96 bits so that chips with similar IDs get different addresses. */
    uint32_t h = w0 ^ (w1 * 0x9E3779B1u) ^ (w2 * 0x85EBCA77u);
    h ^= h >> 16;
    h *= 0x45D9F3Bu;
    h ^= h >> 16;
    uint16_t addr = (uint16_t)(h ^ (h >> 16));
    if (addr == 0x0000u || addr == MESH_ADDR_BROADCAST) {
        addr ^= 0x5A5Au;
    }
    return addr;
}
