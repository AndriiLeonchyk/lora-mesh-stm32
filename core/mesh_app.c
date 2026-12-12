/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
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
    c.backoff_max_ms = 1000u;       /* wide: copies from two paths rarely meet (docs/simulator.md) */
    c.ttl = MESH_APP_DEFAULT_TTL;
    c.duty_permille = 10u;          /* 1 % */
    c.duty_cap_us = 2000000u;       /* at most 2 s of airtime in one burst */
    c.radio = lora_params_default();
    c.hello_period_ms = 30000u;     /* a 12-byte HELLO is ~41 ms: 0.14 % of airtime */
    c.neighbor_timeout_ms = 100000u;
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

    /* First HELLO even sooner, so neighbors learn about us right after a
     * boot. Random sequence start for the same reason as msg_id. */
    neighbor_init(&app->neighbors, app->cfg.neighbor_timeout_ms);
    app->hello_seq = (uint16_t)next_random(app);
    app->next_hello_ms = now_ms + 500u + next_random(app) % (app->cfg.jitter_ms + 1u);
}

void mesh_app_enable_security(mesh_app_t *app, const uint8_t key[SECURE_KEY_SIZE],
                              uint32_t first_counter, uint32_t last_counter)
{
    if (app == NULL || key == NULL) {
        return;
    }
    secure_init(&app->sec, key, first_counter, last_counter);
    replay_init(&app->replay);
    app->secure_on = 1;
}

void mesh_app_require_security(mesh_app_t *app)
{
    if (app != NULL) {
        app->secure_required = 1;
    }
}

void mesh_app_set_node_id(mesh_app_t *app, uint32_t node_id)
{
    if (app != NULL) {
        secure_set_node_id(&app->sec, node_id);
    }
}

void mesh_app_tx_failed(mesh_app_t *app)
{
    if (app != NULL) {
        app->cnt.tx_failed++;
    }
}

uint32_t mesh_app_counters_left(const mesh_app_t *app)
{
    return (app != NULL && app->secure_on) ? secure_remaining(&app->sec) : 0u;
}

void mesh_app_set_counter_range(mesh_app_t *app, uint32_t first_counter, uint32_t last_counter)
{
    if (app != NULL) {
        secure_set_range(&app->sec, first_counter, last_counter);
    }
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

/* A HELLO is one hop only: it updates the neighbor table and is never
 * delivered, forwarded or put into the duplicate cache (it would push out
 * entries of real messages). HELLOs are not encrypted, see security.md. */
static mesh_app_rx_result_t handle_hello(mesh_app_t *app, mesh_app_rx_t *r,
                                         int16_t rssi_dbm, int8_t snr_db, uint32_t now_ms)
{
    r->result = MESH_APP_RX_DROPPED;
    if (r->pkt.src == app->node.addr) {
        /* HELLOs are never forwarded, so this one is not our own echo:
         * another node has the same address. The platform should report
         * it (nonces stay apart thanks to the node id, see secure.h). */
        app->cnt.dropped_own++;
        app->cnt.addr_conflicts++;
        r->reason = MESH_DROP_OWN;
        return r->result;
    }
    r->neighbor = neighbor_on_hello(&app->neighbors, r->pkt.src, r->pkt.msg_id,
                                    rssi_dbm, snr_db, now_ms);
    if (r->neighbor == NEIGHBOR_ERR_ARGS) {
        r->reason = MESH_DROP_INVALID;   /* src 0x0000 or broadcast */
        return r->result;
    }
    if (r->neighbor == NEIGHBOR_TABLE_FULL) {
        app->cnt.neighbors_full++;       /* real neighbors keep their place */
    }
    app->cnt.hello_rx++;
    r->hello = 1;
    r->text_len = 0;
    r->result = MESH_APP_RX_HANDLED;
    return r->result;
}

mesh_app_rx_result_t mesh_app_on_frame(mesh_app_t *app, const uint8_t *frame,
                                       uint8_t len, int16_t rssi_dbm, int8_t snr_db,
                                       uint32_t now_ms, mesh_app_rx_t *out)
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
    r->text = r->pkt.payload;
    r->text_len = r->pkt.len;

    if (r->pkt.type == MESH_TYPE_HELLO) {
        return handle_hello(app, r, rssi_dbm, snr_db, now_ms);
    }

    /* Security first: a frame that is not authentic must not even enter
     * the duplicate cache, or forged frames could block real ones. */
    if (r->pkt.type == MESH_TYPE_SECURE_DATA) {
        if (!app->secure_on ||
            secure_open(&app->sec, &r->pkt, app->rx_text, &r->text_len, &r->counter) != SECURE_OK) {
            app->cnt.dropped_auth++;
            r->app_reason = MESH_APP_DROP_AUTH;
            r->result = MESH_APP_RX_DROPPED;
            return r->result;
        }
        r->secure = 1;
        r->text = app->rx_text;
    } else if (r->pkt.type == MESH_TYPE_DATA && (app->secure_on || app->secure_required)) {
        /* An attacker must not get around encryption by sending in clear. */
        app->cnt.dropped_plain++;
        r->app_reason = MESH_APP_DROP_PLAINTEXT;
        r->result = MESH_APP_RX_DROPPED;
        return r->result;
    }

    /* Replay check BEFORE the duplicate cache: a replayed frame must not
     * enter the cache (a burst of replays would push real entries out).
     * Frames the mesh core drops anyway (ttl 0, our own echo, a recent
     * copy that is still in the cache) are left to it, so that they
     * neither use up a counter nor count as replays. */
    if (r->secure && r->pkt.ttl != 0u && r->pkt.src != app->node.addr &&
        !mesh_dedup_contains(&app->node.seen, r->pkt.src, r->pkt.msg_id) &&
        replay_check(&app->replay, r->pkt.src, r->counter) != REPLAY_ACCEPT) {
        app->cnt.dropped_replay++;
        r->app_reason = MESH_APP_DROP_REPLAY;
        r->result = MESH_APP_RX_DROPPED;
        return r->result;
    }

    mesh_packet_t *fwd = &app->work;
    r->actions = mesh_node_handle_rx(&app->node, &r->pkt, fwd, &r->reason);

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
        int n = (slot != NULL) ? mesh_packet_serialize(fwd, slot->frame, sizeof(slot->frame)) : -1;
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

/* Results of the poll_* helpers. BLOCKED: a frame is due but the duty-cycle
 * budget does not allow it yet. The poll then stops, so that a less urgent
 * (often shorter) frame cannot overtake it and spend the budget first. */
enum { POLL_NOTHING = 0, POLL_SENT = 1, POLL_BLOCKED = -1 };

/* The earliest forward that is due, if the duty cycle allows it. */
static int poll_forward(mesh_app_t *app, uint32_t now_ms, uint8_t *frame, uint8_t *len)
{
    mesh_app_slot_t *best = NULL;
    for (uint32_t i = 0; i < MESH_APP_QUEUE_SIZE; i++) {
        mesh_app_slot_t *s = &app->queue[i];
        if (s->used && time_reached(now_ms, s->due_ms) &&
            (best == NULL || (int32_t)(s->due_ms - best->due_ms) < 0)) {
            best = s;
        }
    }
    if (best == NULL) {
        return POLL_NOTHING;
    }
    if (!duty_allows(app, now_ms, best->len)) {
        return POLL_BLOCKED;
    }
    memcpy(frame, best->frame, best->len);
    *len = best->len;
    best->used = 0;
    app->cnt.forwarded++;
    return POLL_SENT;
}

/* A HELLO: broadcast, ttl 1 (never forwarded), no payload; msg_id is the
 * HELLO sequence number, so receivers can count lost HELLOs. */
static int poll_hello(mesh_app_t *app, uint32_t now_ms, uint8_t *frame, uint8_t *len)
{
    if (app->cfg.hello_period_ms == 0u || !time_reached(now_ms, app->next_hello_ms)) {
        return 0;
    }
    if (!duty_allows(app, now_ms, MESH_HEADER_SIZE + MESH_CRC_SIZE)) {
        return POLL_BLOCKED;
    }
    mesh_packet_t *pkt = &app->work;
    memset(pkt, 0, sizeof(*pkt));
    pkt->version = MESH_PROTOCOL_VERSION;
    pkt->type = MESH_TYPE_HELLO;
    pkt->src = app->node.addr;
    pkt->dst = MESH_ADDR_BROADCAST;
    pkt->msg_id = app->hello_seq;
    pkt->ttl = 1u;
    pkt->len = 0u;
    int n = mesh_packet_serialize(pkt, frame, MESH_MAX_FRAME_SIZE);
    if (n <= 0) {
        return 0;
    }
    *len = (uint8_t)n;
    app->hello_seq++;
    app->cnt.hello_sent++;
    app->next_hello_ms = now_ms + app->cfg.hello_period_ms +
                         next_random(app) % (app->cfg.jitter_ms + 1u);
    return 1;
}

static int poll_own(mesh_app_t *app, uint32_t now_ms, uint8_t *frame, uint8_t *len);

int mesh_app_poll(mesh_app_t *app, uint32_t now_ms, uint8_t *frame,
                  uint8_t *len, mesh_app_tx_kind_t *kind)
{
    if (app == NULL || frame == NULL || len == NULL || kind == NULL) {
        return 0;
    }
    app->cnt.neighbors_lost += neighbor_expire(&app->neighbors, now_ms);

    /* Forwards first: other nodes' messages are already on their way. A
     * frame that is due but waits for duty-cycle budget keeps its turn. */
    int rc = poll_forward(app, now_ms, frame, len);
    if (rc != POLL_NOTHING) {
        *kind = MESH_APP_TX_FORWARD;
        return rc == POLL_SENT;
    }
    rc = poll_own(app, now_ms, frame, len);
    if (rc != POLL_NOTHING) {
        *kind = MESH_APP_TX_OWN;
        return rc == POLL_SENT;
    }
    if (poll_hello(app, now_ms, frame, len) == POLL_SENT) {
        *kind = MESH_APP_TX_HELLO;
        return 1;
    }
    return 0;
}

static void schedule_next_own(mesh_app_t *app, uint32_t now_ms)
{
    app->next_own_ms = now_ms + app->cfg.period_ms +
                       next_random(app) % (app->cfg.jitter_ms + 1u);
}

/* Our own periodic message ("msg N"), encrypted if security is on. */
static int poll_own(mesh_app_t *app, uint32_t now_ms, uint8_t *frame, uint8_t *len)
{
    if (!time_reached(now_ms, app->next_own_ms)) {
        return 0;
    }
    /* No counters left (the platform must give a new range), or security
     * is required but could not be switched on: skip this message (fail
     * closed, never fall back to plaintext). Counted once per message. */
    if ((app->secure_required && !app->secure_on) ||
        (app->secure_on && secure_remaining(&app->sec) == 0u)) {
        app->cnt.seal_failed++;
        schedule_next_own(app, now_ms);
        return POLL_NOTHING;
    }
    char text[24];
    int tlen = snprintf(text, sizeof(text), "msg %lu", (unsigned long)app->own_counter);
    if (tlen <= 0) {
        return 0;
    }
    uint32_t overhead = app->secure_on ? SECURE_OVERHEAD : 0u;
    uint8_t frame_len = (uint8_t)(MESH_HEADER_SIZE + overhead + (uint32_t)tlen + MESH_CRC_SIZE);
    if (!duty_allows(app, now_ms, frame_len)) {
        return POLL_BLOCKED;               /* try again on a later poll */
    }

    mesh_packet_t *pkt = &app->work;
    uint8_t type = app->secure_on ? MESH_TYPE_SECURE_DATA : MESH_TYPE_DATA;
    if (mesh_node_build(&app->node, pkt, type, MESH_ADDR_BROADCAST,
                        app->cfg.ttl, (const uint8_t *)text, (uint8_t)tlen) != MESH_OK) {
        return 0;
    }
    if (app->secure_on &&
        secure_seal(&app->sec, pkt, (const uint8_t *)text, (uint8_t)tlen) != SECURE_OK) {
        app->cnt.seal_failed++;
        return 0;
    }
    int n = mesh_packet_serialize(pkt, frame, MESH_MAX_FRAME_SIZE);
    if (n <= 0) {
        return 0;
    }
    *len = (uint8_t)n;
    app->own_counter++;
    app->cnt.own_sent++;
    schedule_next_own(app, now_ms);
    return POLL_SENT;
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
