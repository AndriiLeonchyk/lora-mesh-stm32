# Non-functional requirements

| Area | Requirement |
|---|---|
| Memory | Firmware fits STM32F103C8 limits (64 KB Flash, 20 KB RAM) |
| Packet size | Max 255 bytes per LoRa frame; up to 227 bytes of text with encryption |
| Reliability | Duplicate messages are dropped; TTL limits the hop count |
| Security | Payload is encrypted and authenticated (AES-CCM); replayed packets are rejected |
| Timing | Non-blocking code: timers and interrupts instead of delays |
| Portability | `core/` has no dependency on the board or radio hardware |
| Regulatory | Transmit power and duty cycle follow local 868 MHz rules (868.0-868.6 MHz sub-band: 1 % duty cycle, at most 14 dBm ERP) |
| Testability | Core logic runs in simulation on a PC |

Status (2 December 2026):

- Portability and testability: met. `core/` and `radio/` have no hardware dependency; 12 host test suites and a multi-node simulator run on a PC and in CI.
- Memory: met. The mesh firmware with encryption and HELLO uses about 32 KB of 64 KB flash and about 5 KB of 20 KB RAM (static data and `.bss`; the rest is stack and heap reserve). No dynamic memory in `core/` or `radio/`.
- Packet size: met. Encrypted frames carry up to 227 bytes of text (243 - 4 counter - 4 node id - 8 tag).
- Reliability: duplicates dropped and TTL enforced (host tests, simulator). Lost frames are not repaired yet (no ACK): delivery in the simulator is 75-95 % depending on topology and traffic.
- Security: data frames are encrypted and authenticated (AES-CCM), replays rejected. HELLO frames are not authenticated yet, see `security.md`.
- Timing: the radio and the mesh logic are non-blocking (DIO0 flag, polling, timestamps). Blocking delays remain only at start-up (radio reset, seed) and when the radio is re-initialised after a failure.
- Regulatory: met in the firmware. 868.1 MHz, 10 dBm, and a 1 % duty-cycle limiter based on the computed time on air for every frame (own, forwarded, HELLO).
