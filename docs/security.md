# Security

Status: AES-128-CCM encryption with replay protection is implemented in `core/` and covered by host tests (`tests/test_crypto.c`, `tests/test_secure.c`). It runs in the mesh firmware (`MESH_ENCRYPT 1`) and was verified over the air on two boards (2 Dec 2026): 10 m through two walls, 27 minutes, no authentication or replay drops (see `docs/hardware.md`).

## What is protected

| Threat | Protection |
|---|---|
| Someone listens to the radio | Message text is encrypted (AES-128 in CTR mode inside CCM) |
| Someone sends forged messages | 8-byte CCM tag over the header and text; frames without a valid tag are dropped and not forwarded |
| Someone changes a frame in transit (destination, sender, msg_id, text) | Same tag: any changed bit is detected (tested for every bit of a frame) |
| Someone records a valid frame and sends it again later | Per-sender counter, 32-counter sliding window (`core/replay.c`) |
| Someone sends unencrypted DATA frames to get around encryption | Dropped when encryption is on |
| Nonce reuse after a reset | Counter range from a boot counter in flash (`platform/stm32/port/boot_counter.c`) |

## What is not protected (known limitations)

- **Traffic analysis and direction finding**: the header (sender, destination, msg_id, size) is in clear, and every transmission can be detected and located. Mitigations are operational: short and rare transmissions, low power.
- **Jamming**: encryption does not help. See the link statistics (PDR, CRC errors, noise floor) for detecting it.
- **TTL is not authenticated**: relays must change it. An attacker can lower it (messages stop early) or raise it (extra hops); both are bounded by duplicate detection.
- **HELLO frames are not authenticated**: they are sent in clear, so nodes find each other even before keys match, and they cost no encryption counters. An attacker can fake a neighbor or inflate its link quality in the neighbor table. Today the table is only reported, not used for forwarding, so this does not redirect traffic; before routing decisions use it, HELLOs must be sealed like SECURE_DATA.
- **One shared network key**: a captured node exposes the key for the whole network, and nodes cannot be revoked one by one. A product would use per-node keys and key rotation.
- **Full chip erase resets the boot counter** (it lives in the last flash page): the node then reuses counter ranges, and so nonces, of earlier boots with the same key. Neighbors that still remember its higher counters reject its first frames as replays until they are restarted. Seen on the boards on 2 Dec 2026 (`boot 1` after an erase). After a full erase, change the key or restart all nodes.
- **Replay table size**: 16 senders. If more than 16 senders are active, the least recently used one is forgotten and one of its old frames could be accepted once more.
- **Educational AES**: written from FIPS-197 and checked against the official vectors, but not hardened (table look-ups are not constant-time). A product would use a vetted library (mbedTLS) or the AES hardware of STM32L4/WL.
- **Key in flash**: anyone with an ST-Link can read it unless readout protection is on (below).

## Keys

- `platform/stm32/port/mesh_key.example.h` holds a **public example key** for tests. The firmware prints `(EXAMPLE KEY)` at start when it is used.
- For a real network copy it to `mesh_key.h` in the same folder, put a random key there and flash the same key into every node. `mesh_key.h` is in `.gitignore`.

## Readout protection (RDP)

Enable it after flashing, so the key cannot be read back through SWD:

1. STM32CubeProgrammer, connect, **OB** (option bytes) tab.
2. **Read Out Protection**: change `AA` (level 0) to `BB` (level 1), **Apply**.

At level 1 the flash cannot be read over SWD. Setting it back to level 0 erases the whole flash, key included. Level 2 is permanent and blocks debugging forever: do not use it on development boards.
