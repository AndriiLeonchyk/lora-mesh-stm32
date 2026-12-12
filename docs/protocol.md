# Mesh protocol (v4)

Status: frame format, deduplication, forwarding, duty-cycle limiting, AES-CCM encryption with replay protection, and HELLO with a neighbor table are implemented and unit-tested on a PC (`core/`). The mesh node firmware runs on two boards (plain DATA verified on hardware; encrypted frames and HELLO verified in host tests). ACK is not implemented yet.

Radio settings: 868.1 MHz, SF7, BW 125 kHz, CR 4/5, 8-symbol preamble, explicit header, hardware payload CRC, private sync word 0x12.

## Frame format

All multi-byte fields are little-endian.

| Field | Size | Description |
|---|---|---|
| version | 1 byte | Protocol version (currently 4) |
| type | 1 byte | 0x01 DATA, 0x02 ACK, 0x03 HELLO, 0x04 SECURE_DATA (since v2) |
| src | 2 bytes | Original sender address |
| dst | 2 bytes | Destination address; 0xFFFF = broadcast |
| msg_id | 2 bytes | Message ID, unique per sender; used for deduplication |
| ttl | 1 byte | Remaining hops |
| len | 1 byte | Payload length in bytes |
| payload | 0..243 bytes | Data; for SECURE_DATA see below (up to 227 bytes of text) |
| crc16 | 2 bytes | CRC16-CCITT (poly 0x1021, init 0xFFFF) over header + payload |

Header is 10 bytes, CRC is 2 bytes, so the maximum payload without encryption is 255 - 12 = 243 bytes.

## Forwarding rules (flooding)

1. On receive, verify the CRC. Drop the frame if it is invalid.
2. If the pair (`src`, `msg_id`) is already in the seen-cache, drop the frame as a duplicate.
3. Otherwise add the pair to the seen-cache (fixed-size ring buffer).
4. If `dst` is this node or broadcast, deliver the payload to the application.
5. If `dst` is not this node (or is broadcast) and `ttl` > 1, decrement `ttl`, recompute the CRC, wait a random backoff delay, and retransmit.

The random backoff reduces collisions when several nodes receive the same frame and try to forward it at once.

### Implementation notes (`core/mesh.c`, `core/dedup.c`)

- A node also drops a frame whose `src` is its own address (its own message echoed back by a neighbor). Packets created with `mesh_node_build()` are added to the seen-cache at once.
- A frame with `ttl` = 0 is treated as invalid and dropped.
- A frame with an unknown `type` is rejected by the parser (`MESH_ERR_TYPE`) and cannot be serialized. Frame types are fixed per protocol version: adding a type requires a new `version`.
- The first `msg_id` after boot is passed to `mesh_node_init()`. On hardware it must be random: if every boot started from 0, neighbors that still remember the node's previous messages would drop its new ones as duplicates. A random 16-bit start makes such a collision unlikely (32 cached ids out of 65536) but not impossible. The firmware seeds it from the chip ID, radio noise and the boot counter in flash: radio noise alone read the same after every reset on the boards, and the first `msg_id` (and HELLO number) repeated.
- A frame addressed to this node is delivered and never forwarded.
- The seen-cache holds the last 32 (`src`, `msg_id`) pairs (`MESH_DEDUP_SIZE`, 128 bytes of RAM). When full, the oldest entry is overwritten.
- Known limitation: the cache has no time-based expiry. In a busy network an entry can be evicted before the last copy of that message arrives, and the node then forwards it a second time. TTL still bounds this. The cache size has to be chosen for the expected traffic (to be measured on hardware).
- `mesh_node_handle_rx()` returns flags: `DELIVER`, `FORWARD`, both (broadcast), or none (drop, with a reason: invalid, own, duplicate, ttl expired). It does not touch the radio; the caller serializes the forwarded copy (which recomputes the CRC) and sends it after `mesh_backoff_ms()`.
- Default backoff in the node: 50..1000 ms (`mesh_app_default_config()`). It was 50..300 ms; the simulator showed that copies of one message arriving over two paths often collided with the narrow range (see [`simulator.md`](simulator.md), finding 4). Cost: up to 1 s extra latency per hop.
- `mesh_backoff_ms()` takes the random number as an argument, so the same code runs on the STM32 (hardware randomness) and in PC tests.

## HELLO frames

Each node periodically broadcasts a HELLO frame with `ttl` = 1 (not forwarded). Receivers record the sender in a neighbor table together with RSSI and a last-seen timestamp.

Frame: type 0x03, `dst` = 0xFFFF, `ttl` = 1, `len` = 0 (12 bytes on air, ~41 ms at SF7). `msg_id` is the sender's **HELLO sequence number**: it starts at a random value after boot and grows by one with every HELLO. No format change, so the version stays 2.

Sending (`core/mesh_app.c`):
- The first HELLO goes out 0.5 s + 0..`jitter` after boot, so neighbors learn about a node quickly; then every `hello_period_ms` (default 30 s) + 0..2 s of jitter.
- Priority is the lowest: forwards, then own messages, then HELLO. HELLOs share the 1 % duty-cycle budget (30 s period = 0.14 % of airtime).
- `hello_period_ms` = 0 switches HELLO off.

Receiving:
- A HELLO is handled before everything else: it is never delivered, never forwarded and **not** put into the duplicate cache (it would push out entries of real messages).
- A HELLO with the node's own address as `src` is dropped as `MESH_DROP_OWN` (another node uses the same address).
- HELLOs are not encrypted, also when encryption is on. See [`security.md`](security.md).

Neighbor table (`core/neighbor.c`):
- Up to 8 neighbors (`NEIGHBOR_MAX`): address, RSSI and SNR of the last HELLO, first and last seen time, HELLOs heard and missed.
- **Missed HELLOs** come from gaps in the sequence numbers (with wrap-around 65535 → 0). A jump of more than 16 or a step back means the neighbor rebooted with a new random start; it is not counted as loss. Link quality = heard / (heard + missed). This measures the link from the neighbor to us; the other direction is measured by the neighbor.
- The same sequence number twice (`NEIGHBOR_REPEATED`) refreshes the signal values but is not counted.
- A neighbor not heard for `neighbor_timeout_ms` (default 100 s, about 3 missed HELLOs) is removed. When the table is full, the neighbor heard longest ago is replaced, but only if it has been silent for more than half the timeout; otherwise the new node is not stored (`NEIGHBOR_TABLE_FULL`). HELLOs are not authenticated, so this keeps HELLOs from made-up addresses from pushing real neighbors out.
- A HELLO that carries our own address cannot be our echo (HELLOs are never forwarded): another node has the same address. It is counted as an address conflict and the firmware logs `ADDRESS CONFLICT`.
- The table is reported in the firmware log (`NEIGHBORS ...` after the `NODE` line). Forwarding does not use it yet; it is the basis for smarter flooding or routing later.

## Encrypted frames (SECURE_DATA, v4)

Version history: v1 had DATA, ACK and HELLO. v2 added type 0x04 SECURE_DATA with AES-128. v3 (Dec 2026) keeps the same frame layout but uses AES-256 with a 32-byte network key, after a code review. v4 (Dec 2026) adds a 4-byte node id to the payload and the nonce, so two nodes whose 16-bit addresses collide never share a nonce (every boot counter starts at 1, so `src` + counter alone could repeat on two boards). A node rejects frames of another version, so all nodes must run the same version (an older node would otherwise count every new frame as an authentication failure).

Payload of a SECURE_DATA frame:

| Field | Size | Description |
|---|---|---|
| counter | 4 bytes | Sender's frame counter, little-endian, in clear |
| node id | 4 bytes | Sender's node id (hash of the 96-bit chip UID), little-endian, in clear |
| ciphertext | 0..227 bytes | AES-256-CCM encrypted text |
| tag | 8 bytes | CCM authentication tag (MIC) |

- Cipher: AES-256-CCM (NIST SP 800-38C, RFC 3610) with a pre-shared 32-byte network key, tag length 8, L = 2 (`core/aes.c`, `core/ccm.c`, `core/secure.c`).
- Nonce (13 bytes): `src` (2, big-endian) | `counter` (4, big-endian) | `node id` (4, big-endian) | 3 zero bytes. It must never repeat for one key, so a sender never reuses a counter, and the node id separates nodes that share an address. The node id is not in the AAD, but it is in the nonce: a changed id gives a wrong tag.
- Authenticated header (AAD, 9 bytes): `version`, `type`, `src` (LE), `dst` (LE), `msg_id` (LE), `len`. `ttl` is **not** included because every relay decrements it.
- Counter ranges: on STM32 a boot counter in flash gives boot N the counters `N << 16 .. (N << 16) | 0xFFFF`. When a range is used up the node takes the next boot value; sealing never goes past the range. The boot counter is stored power-loss safe in two flash pages (`core/flash_log.c`): the new value is written before an old page is erased.
- Frame CRC16 is kept: it rejects radio noise cheaply before any AES work.

Receive order (`core/mesh_app.c`):

1. CRC and format (`mesh_packet_parse`).
2. SECURE_DATA: verify the tag and decrypt. Failure: drop, do **not** forward, and do not touch the duplicate cache (forged frames must not block real ones). With encryption on, or required by the firmware (`mesh_app_require_security`), plain DATA frames are dropped (no downgrade).
3. Replay check on (`src`, `counter`): a 32-counter sliding window per sender for the 16 most recently active senders (`core/replay.c`). An old frame that has left the duplicate cache is caught here. It runs **before** the duplicate cache, so replayed frames never enter the cache and cannot push real entries out. Frames the next step drops anyway (`ttl` 0, our own echo, a copy still in the cache) skip it, so a copy with a lowered TTL cannot use up the counter of the real frame. The window survives a reboot of the receiver: checkpoints go to flash every 16 counters per sender and are loaded at start (`platform/stm32/port/replay_store.c`).
4. Duplicate / own / TTL checks (`mesh_node_handle_rx`), as in v1.
5. Deliver the decrypted text and/or forward the frame unchanged except for `ttl` and the CRC.

Relays hold the network key, so they forward only authentic frames. Limitations are listed in [`security.md`](security.md).

## Open questions

- Retransmission and ACK strategy for unicast messages
- Authenticated HELLO, and using the neighbor table for forwarding decisions
- Seen-cache size for the real traffic level
- Persistent boot counter also for `msg_id` (the encryption counter already uses one)