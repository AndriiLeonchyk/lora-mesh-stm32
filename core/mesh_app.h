/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#ifndef MESH_APP_H
#define MESH_APP_H

/* Mesh node application: everything a node does between the radio and
 * the user, with no hardware dependency.
 *
 *   - sends its own message (broadcast "msg N") every period, with jitter
 *     so that nodes do not keep talking at the same moment;
 *   - checks every received frame and decides: deliver / forward / drop;
 *   - delays each forward by a random backoff, so that neighbors that
 *     heard the same packet do not retransmit at the same time;
 *   - never transmits beyond the 1 % duty-cycle budget;
 *   - broadcasts a one-hop HELLO every hello_period_ms and keeps a table of
 *     the neighbors it hears (see neighbor.h).
 *
 * With a network key (mesh_app_enable_security), own messages are sent as
 * encrypted SECURE_DATA frames, and only frames with a valid tag and a
 * fresh counter are delivered or forwarded.
 *
 * The platform calls three functions: mesh_app_on_frame() for every
 * received frame, mesh_app_poll() in the main loop to get the next frame
 * to transmit, and gives the current time in milliseconds. The same code
 * runs on STM32 and in the PC tests / simulator. */

#include <stdint.h>

#include "airtime.h"
#include "duty_cycle.h"
#include "mesh.h"
#include "neighbor.h"
#include "packet.h"
#include "replay.h"
#include "secure.h"

#define MESH_APP_QUEUE_SIZE   4u      /* frames waiting to be forwarded */
#define MESH_APP_DEFAULT_TTL  3u      /* hops for own messages */

typedef struct {
    uint32_t period_ms;        /* own message period, e.g. 10000 */
    uint32_t jitter_ms;        /* random extra delay 0..jitter_ms */
    uint32_t backoff_min_ms;   /* forward delay range */
    uint32_t backoff_max_ms;
    uint8_t  ttl;              /* TTL of own messages */
    uint16_t duty_permille;    /* 10 = 1 % */
    uint32_t duty_cap_us;      /* largest burst of airtime */
    lora_params_t radio;       /* for the time-on-air calculation */
    uint32_t hello_period_ms;  /* HELLO period (+ jitter); 0 = no HELLO */
    uint32_t neighbor_timeout_ms; /* forget a neighbor silent this long */
} mesh_app_config_t;

/* period 10 s + 0..2 s, backoff 50..1000 ms, TTL 3, 1 % with a 2 s burst,
 * HELLO every 30 s + 0..2 s, neighbor forgotten after 100 s (~3 HELLOs lost). */
mesh_app_config_t mesh_app_default_config(void);

typedef struct {
    uint8_t  used;
    uint32_t due_ms;           /* when to transmit */
    uint8_t  len;
    uint8_t  frame[MESH_MAX_FRAME_SIZE];
} mesh_app_slot_t;

typedef struct {
    uint32_t own_sent;         /* own messages transmitted */
    uint32_t forwarded;        /* frames retransmitted for others */
    uint32_t rx_frames;        /* valid mesh frames received */
    uint32_t rx_invalid;       /* not a valid mesh frame (CRC, format) */
    uint32_t delivered;        /* passed to the application */
    uint32_t dropped_own;      /* our own packet came back */
    uint32_t dropped_dup;      /* already seen */
    uint32_t dropped_ttl;      /* no hops left */
    uint32_t queue_full;       /* forward lost: queue full */
    uint32_t duty_waits;       /* a frame had to wait for duty-cycle budget */
    uint32_t dropped_auth;     /* tag mismatch: forged, tampered or other key */
    uint32_t dropped_replay;   /* valid frame received again later */
    uint32_t dropped_plain;    /* unencrypted DATA while security is on */
    uint32_t seal_failed;      /* own message skipped: no counters, or security required but off */
    uint32_t tx_failed;        /* the radio did not take a frame (counted as sent above) */
    uint32_t addr_conflicts;   /* a HELLO came from another node with our address */
    uint32_t neighbors_full;   /* HELLO of a new node ignored: neighbor table full */
    uint32_t hello_sent;       /* HELLO frames transmitted */
    uint32_t hello_rx;         /* HELLO frames received from neighbors */
    uint32_t neighbors_lost;   /* neighbors removed after the timeout */
} mesh_app_counters_t;

typedef struct {
    mesh_app_config_t cfg;
    mesh_node_t       node;
    duty_cycle_t      duty;
    mesh_app_slot_t   queue[MESH_APP_QUEUE_SIZE];
    uint32_t          next_own_ms;
    uint32_t          next_hello_ms;
    uint16_t          hello_seq;   /* msg_id of the next HELLO */
    neighbor_table_t  neighbors;
    uint32_t          own_counter;
    uint32_t          rng;     /* xorshift32 state, never 0 */
    uint8_t           duty_waiting;
    uint8_t           secure_on;
    uint8_t           secure_required;   /* never send or accept plaintext DATA */
    secure_ctx_t      sec;
    replay_t          replay;
    uint8_t           rx_text[SECURE_MAX_TEXT];   /* last decrypted message */
    mesh_packet_t     work;    /* scratch packet: keeps ~260 B off the small MCU stack */
    mesh_app_counters_t cnt;
} mesh_app_t;

/* Result of mesh_app_on_frame(), for logging. */
typedef enum {
    MESH_APP_RX_INVALID = 0,   /* bad CRC / not our format: ignored */
    MESH_APP_RX_DROPPED,       /* valid, but own / duplicate / TTL expired */
    MESH_APP_RX_HANDLED        /* delivered and/or queued for forwarding,
                                  or a HELLO recorded in the neighbor table */
} mesh_app_rx_result_t;

/* Drops decided by the security layer (the mesh core has its own reasons). */
typedef enum {
    MESH_APP_DROP_NONE = 0,
    MESH_APP_DROP_AUTH,        /* tag mismatch */
    MESH_APP_DROP_REPLAY,      /* counter already used / too old */
    MESH_APP_DROP_PLAINTEXT    /* unencrypted DATA while security is on */
} mesh_app_drop_t;

typedef struct {
    mesh_app_rx_result_t result;
    uint8_t              actions;   /* MESH_ACTION_* flags */
    mesh_drop_reason_t   reason;    /* when dropped */
    int                  parse_status; /* mesh_status_t when invalid */
    uint8_t              queued;    /* 1 if a forward was queued */
    mesh_app_drop_t      app_reason;/* security drop, if any */
    uint8_t              secure;    /* 1 if the frame was encrypted and verified */
    uint32_t             counter;   /* sender's counter (secure frames) */
    const uint8_t       *text;      /* message text: decrypted, or the plain payload */
    uint8_t              text_len;
    uint8_t              hello;     /* 1 if the frame was a neighbor's HELLO */
    neighbor_result_t    neighbor;  /* for a HELLO: new / updated / repeated */
    mesh_packet_t        pkt;       /* the received packet (if valid) */
} mesh_app_rx_t;

typedef enum {
    MESH_APP_TX_OWN = 1,
    MESH_APP_TX_FORWARD = 2,
    MESH_APP_TX_HELLO = 3
} mesh_app_tx_kind_t;

/* seed: any value that differs between boots (chip ID, radio noise,
 * timer). It picks the first msg_id and drives the backoff / jitter. */
void mesh_app_init(mesh_app_t *app, uint16_t addr, uint32_t seed,
                   const mesh_app_config_t *cfg, uint32_t now_ms);

/* Switches on encryption with the network key. Own messages use counters
 * first_counter..last_counter (see secure.h); frames without a valid tag
 * are dropped and not forwarded. */
void mesh_app_enable_security(mesh_app_t *app, const uint8_t key[SECURE_KEY_SIZE],
                              uint32_t first_counter, uint32_t last_counter);

/* Fail closed: this node must not run without encryption. Plain DATA is
 * then never sent or accepted, even if mesh_app_enable_security() was not
 * called (e.g. the boot counter in flash could not be read). */
void mesh_app_require_security(mesh_app_t *app);

/* Sets the node id that goes into every nonce (secure_node_id_from_uid). */
void mesh_app_set_node_id(mesh_app_t *app, uint32_t node_id);

/* The platform could not hand a polled frame to the radio. Counts it; the
 * duty-cycle budget is not given back (the radio may have sent part of it). */
void mesh_app_tx_failed(mesh_app_t *app);

/* Counters left for own messages (0 = give a new range, see secure.h). */
uint32_t mesh_app_counters_left(const mesh_app_t *app);
void mesh_app_set_counter_range(mesh_app_t *app, uint32_t first_counter, uint32_t last_counter);

/* Handles a frame received from the radio (raw bytes). rssi_dbm / snr_db
 * are the packet's signal values from the radio (NEIGHBOR_RSSI_UNKNOWN and
 * 0 if not known); they are stored in the neighbor table for HELLOs. */
mesh_app_rx_result_t mesh_app_on_frame(mesh_app_t *app, const uint8_t *frame,
                                       uint8_t len, int16_t rssi_dbm, int8_t snr_db,
                                       uint32_t now_ms, mesh_app_rx_t *out);

/* Asks for the next frame to transmit now. Returns 1 and fills frame /
 * len / kind if something is due and the duty-cycle budget allows it
 * (the budget is spent); returns 0 otherwise. frame must hold
 * MESH_MAX_FRAME_SIZE bytes. Order: forwards, own message, HELLO. A frame
 * that is due but waits for duty-cycle budget is not overtaken by a less
 * urgent one. Also removes neighbors that timed out. */
int mesh_app_poll(mesh_app_t *app, uint32_t now_ms, uint8_t *frame,
                  uint8_t *len, mesh_app_tx_kind_t *kind);

/* Number of frames waiting in the forward queue. */
uint32_t mesh_app_queued(const mesh_app_t *app);

/* Derives a node address from a chip unique ID (e.g. STM32 96-bit UID).
 * Never returns 0x0000 or the broadcast address 0xFFFF. */
uint16_t mesh_app_addr_from_uid(uint32_t w0, uint32_t w1, uint32_t w2);

#endif /* MESH_APP_H */
