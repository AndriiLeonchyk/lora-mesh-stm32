# lora-mesh-stm32

[![tests](https://github.com/AndriiLeonchyk/lora-mesh-stm32/actions/workflows/tests.yml/badge.svg)](https://github.com/AndriiLeonchyk/lora-mesh-stm32/actions/workflows/tests.yml)

Experimental LoRa mesh network on STM32 (C) with AES-CCM encryption.

Live monitor for this network: [lora-mesh-monitor](https://github.com/AndriiLeonchyk/lora-mesh-monitor) (Python) reads the gateway node's UART log and shows every node with its route, delivery ratio, RSSI and SNR.

## Status
Work in progress (started November 2026). 
Currently done: 
- Repository structure
- Project goals and packet format design (see `docs/protocol.md`)
- Packet serialization with CRC16 (`core/packet.c`)
- Mesh core: message deduplication, flooding forward decisions with TTL, random backoff (`core/dedup.c`, `core/mesh.c`)
- SX1276 register map (`radio/sx1276_regs.h`)
- SX1276 driver: SPI register access, reset, `RegVersion` check, LoRa set-up (frequency, power, SF), non-blocking transmit and continuous receive with the DIO0 interrupt, packet RSSI/SNR, behind a platform interface (`radio/sx1276.c`); STM32 port in `platform/stm32/port`
- Radio link test firmware: one board sends `ping N` every 5 s (0.8 % duty cycle at 868.1 MHz), the other receives and logs RSSI/SNR over UART
- Mesh node firmware (same build on every board): node address from the STM32 unique ID, random first msg_id, own broadcast every ~30 s, HELLO every ~30 s with a neighbor table, deliver / forward / drop through the mesh core, forward after a random 50-1000 ms backoff (range chosen with the simulator), 1 % duty-cycle limiter based on the computed time on air (`core/mesh_app.c`, `core/duty_cycle.c`, `core/airtime.c`)
- AES-256 block cipher (AES-128 too, for the RFC 3610 vectors) and AES-CCM authenticated encryption, checked against the FIPS-197, SP 800-38A and RFC 3610 test vectors (`core/aes.c`, `core/ccm.c`)
- Encrypted mesh frames (protocol v4, `SECURE_DATA`): AES-256-CCM with the header as authenticated data, per-sender counter and a node id from the chip UID in the nonce, sliding-window replay protection that survives a reboot (checkpoints in flash), no plaintext downgrade (fails closed if encryption cannot start), counter ranges from a boot counter in flash (`core/secure.c`, `core/replay.c`, `platform/stm32/port/boot_counter.c`, `platform/stm32/port/replay_store.c`); see [`docs/security.md`](docs/security.md)
- Power-loss safe flash storage: two pages, write the new record before erasing the old page, CRC per record; tested with a power cut at every flash operation (`core/flash_log.c`)
- Low power, first step: radio events by interrupt, CPU asleep (`WFI`) between events, CPU busy time in the log (`platform/stm32/port/low_power.c`, [`docs/power.md`](docs/power.md))
- Fixes from an external code review, with the reasoning: [`docs/review-2026-12.md`](docs/review-2026-12.md)
- Link quality statistics for range and interference tests: packet delivery ratio from sequence-number gaps, duplicates, CRC errors, RSSI/SNR average and range, noise floor (`core/link_stats.c`)
- LoRa time-on-air calculator (`tools/lora_airtime.py`)
- Host unit tests for all of the above
- Board bring-up: 72 MHz clock from the 8 MHz crystal, SPI1, USART1 and radio pins configured in STM32CubeMX; the firmware runs on both Blue Pill boards
- Mesh firmware tested on the two boards: the gateway delivers and relays the other node's messages, observed live with [lora-mesh-monitor](https://github.com/AndriiLeonchyk/lora-mesh-monitor)
- **Encrypted mesh with HELLO verified over the air** (2 Dec 2026): 10 m apart through two walls, 27 minutes: 54/54 encrypted messages delivered one way, 53/53 the other, 53 of 54 HELLOs, no authentication or replay drops (see below)
- Multi-node network simulator on a PC (`platform/sim`, `docs/simulator.md`)
- First outdoor range test (2 Dec 2026, ping firmware, SF7, 10 dBm, transmitter inside a car): 100 % at 20 m, about half of the pings at 200 m, nothing at 500 m (see below)
Planned:
- Range test with better placement and settings: transmitter outside the car, receiver at a window, 14 dBm, SF9/SF10

## Features (planned)
- SX1276 (RFM95W) driver over SPI
- Custom packet format with CRC16
- Flooding with TTL and message deduplication
- Retransmission with random backoff
- Neighbor discovery with HELLO packets
- AES-CCM payload encryption with replay protection
- Python tools for testing and measurements

## Project structure
```
core/              mesh logic in portable C, no hardware dependency
  packet.c/.h      frame serialization and parsing
  crc16.c/.h       CRC-16/CCITT-FALSE
  dedup.c/.h       cache of recently seen messages
  mesh.c/.h        deliver / forward / drop decisions, backoff
  link_stats.c/.h  PDR, losses, CRC errors, RSSI/SNR, noise floor
  airtime.c/.h     LoRa time on air (integer version of the Python tool)
  duty_cycle.c/.h  1 % duty-cycle limiter (airtime budget)
  mesh_app.c/.h    mesh node: own messages, forward queue with backoff, counters
  aes.c/.h         AES-256 / AES-128 block cipher (encryption direction)
  ccm.c/.h         AES-CCM: encryption + authentication tag
  secure.c/.h      encrypted mesh payload (counter | ciphertext | tag)
  replay.c/.h      replay protection, sliding window per sender
  neighbor.c/.h    neighbor table from HELLO frames: RSSI/SNR, link quality, timeout
  flash_log.c/.h   power-loss safe record log in two flash pages
radio/             SX1276 (RFM95W) driver, no MCU dependency
  sx1276_regs.h    register map
  sx1276.c/.h      register access, reset, LoRa configuration, TX/RX
platform/stm32/
  node/            STM32CubeMX project: mesh node firmware for the Blue Pill
  port/            SX1276 platform functions on STM32 HAL (SPI1, PA4, PB0, DIO0 flag),
                   flash access, boot counter and replay checkpoints in flash,
                   sleep between events, example network key
tests/             host unit tests (run on a PC)
tools/             Python helper tools
docs/              protocol, security, hardware and requirements
```

## Hardware
- 2 × STM32F103C8T6 ("Blue Pill") boards
- ST-Link V2 programmer (SWD)
- 2 × HopeRF RFM95W-868 (SX1276) LoRa modules, 868 MHz
- Antennas for 868 MHz
- Planned for the receiver node: 1602 LCD with an I2C (PCF8574) backpack and an RGB LED

Pinout: [`docs/pinout.md`](docs/pinout.md). Wiring tips and the bring-up log: [`docs/hardware.md`](docs/hardware.md).

## Packet format
Every frame has a 10-byte header, a payload and a CRC16. Multi-byte fields are little-endian.

| Field | Size | Description |
|---|---|---|
| version | 1 B | Protocol version (4) |
| type | 1 B | DATA, ACK or HELLO |
| src | 2 B | Address of the node that created the message |
| dst | 2 B | Destination address, `0xFFFF` = broadcast |
| msg_id | 2 B | Message number, used to drop duplicates |
| ttl | 1 B | Hops left |
| len | 1 B | Payload length |
| payload | 0..243 B | Data |
| crc16 | 2 B | CRC-16/CCITT-FALSE over header and payload |

Full specification and forwarding rules: [`docs/protocol.md`](docs/protocol.md).

## How a node handles a received frame
1. Check the CRC; drop the frame if it is corrupted.
2. Drop it if it is the node's own message coming back, or a message already seen (`src` + `msg_id`).
3. Deliver it to the application if it is addressed to this node or to everyone.
4. If someone else still needs it and `ttl` > 1, wait a random delay and retransmit it with `ttl` - 1.

## Build & run
### Host unit tests (PC)
Requires `gcc` on PATH (for example MSYS2 UCRT64). From the repository root:
```
.\tests\run_tests.ps1
```
On Linux or macOS: `sh tests/run_tests.sh`. The same tests run automatically on GitHub for every push (GitHub Actions).

### STM32 firmware
Open `platform/stm32/node` in VS Code with the STM32Cube extension and run **Build**.

### Mesh node
With `APP_MESH 1` (default) in `main.c`, every board runs the same mesh node firmware. Log of node `0E0C` talking to node `4501` (two boards, 29 Nov 2026):
```
Mesh node 0E0C, first msg_id 40490
TX own #40490 ttl 3: msg 0
DROP own echo: from 0E0C #40490 ttl 2, RSSI -20
RX DELIVER+FWD: from 4501 #37448 ttl 3, RSSI -22 SNR 10: msg 5
TX fwd: from 4501 #37448 ttl 2
TX own #40491 ttl 3: msg 1
DROP own echo: from 0E0C #40491 ttl 2, RSSI -21
```
Each node broadcasts its own message, the other node delivers it and floods it on with TTL - 1, and the sender recognises its own message coming back and drops it. Every 60 s a `NODE` line sums up the counters.

**Encrypted, with HELLO** (2 Dec 2026, boards 5 m apart with one wall between them, node `0E0C`):
```
RX DELIVER+FWD [enc]: from 4501 #4387 ttl 3, RSSI -73 SNR 9: msg 32
TX fwd: from 4501 #4387 ttl 2
TX own #38846 ttl 3 [enc, 30 B on air]: msg 40
DROP own echo: from 0E0C #38846 ttl 2, RSSI -74
RX HELLO from 4501 #30030, RSSI -74 SNR 9
NODE 0E0C: sent 44, fwd 34, rx 80, delivered 34, dup 0, own echo 35, ttl 0, bad 3, queue full 0, duty waits 0, auth 0, replay 0, plain 0
NEIGHBORS 1 (hello sent 16, rx 11, lost 3)
  4501: RSSI -74 SNR 9, link 100% (4 heard, 0 missed), 28 s ago
```

| Distance | RSSI | SNR | Result |
|---|---|---|---|
| ~10 cm | -20 to -26 dBm | 9 dB | works for minutes, then bursts of CRC errors, corrupted SPI reads and resets: receiver overload and RF pickup on the wires |
| ~1 m (one module shielded by a hand) | -45 to -52 dBm | 9-10 dB | stable |
| 5 m, one wall | -63 to -82 dBm | 9-10 dB | stable for 8 min: 48/48 and 48/49 messages (100 % / 98 %) |
| 10 m, two walls | -77 to -101 dBm (average -84) | 7-12 dB | stable for 27 min: 54/54 and 53/53 messages (100 %), HELLO 98 %, 3 LoRa CRC errors |

LoRa at SF7 receives down to about -120 dBm, so 10 m through two walls still leaves about 35 dB of margin: the next test is outdoors. The `lost` neighbors in this log came from a timing bug found here and fixed since (`fix: neighbor stamped after the expiry check ...`). After ~7 minutes the duty-cycle limiter started to hold frames back (`duty waits`): with a message every 10 s a node used ~1.5 % of airtime, so the firmware now sends every 30 s. Details: [`docs/hardware.md`](docs/hardware.md).

#### First outdoor range test (2 Dec 2026)

Ping firmware (one `ping N` every 5 s), SF7, BW 125 kHz, 868.1 MHz, 10 dBm, wire antennas. The receiver stayed indoors behind a wall with its log on a PC; the transmitter lay on the seat of a car, which drove away. This is a worst case: the metal car body alone costs roughly 10-20 dB.

| Transmitter | Pings | Delivered | RSSI | SNR |
|---|---|---|---|---|
| 20 m, car parked outside | 60 | 60 (100 %), no CRC errors | -84 to -98 dBm (average -91) | 9 dB |
| 200 m, car on the street | 24 | 11 (46 %), 5 more heard with CRC errors | -116 to -130 dBm | -9 to +4 dB |
| 500 m | - | none after the car left the 200 m point | - | - |

At 200 m the link is at the SF7 limit: SF7 demodulates down to about -7.5 dB SNR, and the measured SNR was -5 to -9 dB, so about half of the packets were lost or corrupted. Every packet that did arrive was correct and in order. Steps for the next test, roughly in order of gain: transmitter on the dashboard or outside the car (+10-15 dB), receiver at a window, 14 dBm instead of 10 dBm (+4 dB, still within the 868.1 MHz limit), SF9 or SF10 (about +2.5 dB per step, at the cost of longer airtime under the 1 % duty cycle), a proper 868 MHz antenna.

### Network simulator
Several virtual nodes run the real node code over a simulated radio (time on air, collisions, half duplex, loss, failing nodes):
```
.\platform\sim\build_sim.ps1
.\platform\sim\mesh_sim.exe line 600
```
Scenarios `line`, `ring`, `grid`, `dense`, `hidden`. Model, options and findings (TTL vs. network diameter, duty-cycle limit at the busiest relay, broadcast storm, colliding copies in a ring): [`docs/simulator.md`](docs/simulator.md).

### Radio link test
Set `APP_MESH` to `0` for the two-board link test below.

In `platform/stm32/node/Core/Src/main.c` set `RADIO_ROLE_TX` to `1` for the transmitter or `0` for the receiver, build and flash each board. The receiver prints every packet to USART1 (PA9, 115200 8N1):
```
RX 7 B, RSSI -48 dBm, SNR 9 dB: ping 12
...
STATS PDR 100.0% (20/20), lost 0, dup 0, CRC 0, RSSI -27 [-37..-24] dBm, SNR 9 dB, noise -118 dBm
```
On-board LED (PC13):

| LED | Meaning |
|---|---|
| 3 quick flashes at start | radio found and configured |
| toggles on every packet | transmitter: packet sent (every 5 s); receiver: packet received |
| 2 flashes, pause | `RegVersion` read as `0x00`: no power, or NSS/SCK/MISO not connected |
| 3 flashes, pause | `RegVersion` read as `0xFF`: MISO floating or chip held in reset |
| 4 flashes, pause | other start-up error (unstable contact, SPI error) |

### Tools
LoRa time-on-air calculator (SF7..SF12, bit rate and packets per hour under a duty-cycle limit):
```
python tools/lora_airtime.py
python tools/lora_airtime.py --payload 60 --bw 250
```

Example for a 20-byte frame, BW 125 kHz, CR 4/5, 1 % duty cycle:

| SF | Bit rate, bit/s | Time on air, ms | Packets per hour |
|---|---|---|---|
| 7 | 5469 | 56.6 | 636 |
| 9 | 1758 | 185.3 | 194 |
| 12 | 293 | 1318.9 | 27 |

## Test results
Host unit tests, run on a PC:
- `tests/test_packet.c`: packet round trip, CRC error, version, length and argument checks
- `tests/test_crc16.c`: CRC-16/CCITT-FALSE check values, every single-bit error detected, residue property
- `tests/test_packet_edge.c`: empty payload, all frame types, unknown types rejected, wire layout, field extremes, any bit flip in a frame rejected, length and size boundaries
- `tests/test_sx1276_regs.c`: SX1276 register map constants (868 MHz frequency word, SPI read/write bit, operating modes, IRQ flags)
- `tests/test_sx1276.c`: SX1276 driver against a simulated chip (registers, FIFO, reset, sleep-only LoRa switch): SPI read/write bit, burst and FIFO access, reset and `RegVersion` check, missing chip detected, full LoRa configuration at SF7 and SF12, argument checks, NSS released after an SPI error; transmit (FIFO, payload length, TxDone on DIO0), continuous receive (packet position from `RegFifoRxCurrentAddr`, CRC error, buffer too small), RSSI/SNR formula, and an end-to-end exchange between two simulated radios
- `tests/test_mesh.c`: deduplication cache (including eviction), deliver/forward/drop decisions, own-packet echo, packet building and `msg_id` wrap-around, reboot with the same vs a new first `msg_id`, backoff range, a 4-node multi-hop line scenario
- `tests/test_mesh_app.c`: time on air equal to the Python tool, duty-cycle budget (including a one-hour run that stays under 1 %), node addresses from chip IDs, own message schedule, invalid frames, forward backoff and full queue, frames held back by the duty cycle, a forward waiting for duty-cycle budget not overtaken by the own message or HELLO, and a simulated line network A - B - C where every message from A reaches C through B exactly once
- `tests/test_crypto.c`: AES-128 and AES-256 against FIPS-197 and SP 800-38A vectors, key expansion for both, AES-256-CCM vectors, AES-CCM against RFC 3610 vector #1 and vectors cross-checked with Python `cryptography` (no header, header only, multi-block, 300-byte header, tags of 4/8/16 bytes), every single-bit change of payload, header or tag rejected with the output wiped, wrong key and wrong nonce rejected, in-place operation, argument checks
- `tests/test_secure.c`: replay window (late, duplicate, too old, eviction, checkpoint schedule, a recorded frame replayed after the receiver rebooted), seal/open round trip through the frame format, TTL change accepted while any other header change, counter, ciphertext or tag change is rejected, wrong key, nonce differs between senders, counter range exhaustion, and secure mesh nodes: delivery and forward through a relay, an outsider with another key or no encryption cannot read or inject (and is not forwarded), a recorded frame sent again after it left the duplicate cache is rejected
- `tests/test_link_stats.c`: delivery ratio with late start, gaps, rounding, duplicates, transmitter restart, RSSI/SNR/noise averages and report text, small buffers, parsing of `ping N`
- `tests/test_neighbor.c`: neighbor table (new / updated / repeated HELLO, lost HELLOs from sequence gaps with wrap-around, reboot not counted as loss, timeout across the tick wrap, full table replaces the oldest, argument checks) and HELLO in the node: frame format and schedule, switched off, one hop only and kept out of the duplicate cache, sent in clear with encryption on, and an A - B - C network where A and C see only B, and B forgets C after it is switched off
- `tests/test_flash_log.c`: two-page flash log on a fake flash with real NOR rules: counter across many page switches, a power cut at every flash operation (counter never goes back, compacted state never lost), compaction too big, argument checks
- `tests/test_stm32_store.c`: the STM32 boot counter and replay store on a RAM fake of the flash: page switches, update from the old single-page counter, replay table across a reboot
- `tests/test_sim.c`: simulator radio model (hidden-node collision, partial overlap, half duplex, random loss, switched-off node) and mesh scenarios: TTL limit in a 5-node line, a ring where each message is forwarded at most once per node, copies colliding in a ring and a wider backoff fixing it, a relay that fails and comes back, deterministic runs

All fourteen suites pass. On hardware, two nodes exchange packets: the transmitter sends a ping every 5 s and the receiver logs every one over UART. First measurement (boards on one desk, 10 dBm): RSSI -26 to -37 dBm, SNR 8-9 dB; measured airtime of a 6-byte ping: 36 ms, as `tools/lora_airtime.py` predicts. Bring-up problems and fixes are logged in [`docs/hardware.md`](docs/hardware.md).

## Roadmap
- [x] Packet format with CRC16
- [x] Mesh core: deduplication, TTL flooding, random backoff
- [x] SX1276 register map
- [x] Board bring-up: 72 MHz HSE clock, SPI1, USART1 and radio pins configured, firmware runs on both boards
- [x] Mesh node application (flooding, dedup, backoff, duty cycle) with a simulated 3-node network in the host tests
- [x] Mesh node firmware verified on the two boards (deliver, forward, own-echo drop)
- [x] Multi-node network simulator on a PC (collisions, hidden nodes, failing relay, many nodes)
- [x] SX1276 SPI driver with host tests against a simulated chip
- [x] First hardware test: read `RegVersion` = `0x12`
- [x] LoRa TX/RX with the DIO0 interrupt (driver and host tests)
- [x] Two-node ping test on hardware
- [x] Two-node LoRa link on real hardware, first range points indoors (10 cm, 1 m, 5 m through a wall, 10 m through two walls)
- [x] First outdoor range test: 200 m from a car at SF7 / 10 dBm
- [ ] Outdoor range test with the transmitter outside the car, 14 dBm and higher SF
- [x] HELLO frames and neighbor table (host-tested; firmware prints the table)
- [x] AES-128 and AES-CCM with official test vectors
- [x] Encrypted packet format (protocol v2) and replay protection, host-tested
- [x] Code review fixes: AES-256 (protocol v3), replay table kept across reboots, power-loss safe flash, sleep between events (host-tested)
- [x] Second review: node id in the nonce (protocol v4), fail closed without encryption, no flash wear on a failed counter refill, duty cycle uses the real radio settings, replays kept out of the duplicate cache, neighbor table protected from fake HELLOs (host-tested)
- [ ] Check the review fixes on the boards; measure the current with and without sleep
- [x] Encrypted mesh with HELLO verified over the air on the two boards

## Limitations
- Early-stage educational project, not production-ready
- Mesh forwarding is verified in host tests and the simulator; on hardware there are only two nodes, so multi-hop is not yet verified over the air
- Outdoor range was measured once, in a worst case (transmitter inside a car, receiver indoors, SF7, 10 dBm): about 200 m at the edge of the link; a test with better placement and higher SF is still to be done
- Encryption design is not security-audited; limitations are listed in `docs/security.md`

## License
MIT
