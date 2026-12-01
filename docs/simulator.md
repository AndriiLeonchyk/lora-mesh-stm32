# Network simulator

Only two boards exist, so multi-hop behaviour (relays, loops, a failing node, many nodes on one channel) is studied on a PC. Every virtual node runs the **real node code** (`core/mesh_app.c`, the same as the STM32 firmware); only the radio is simulated (`platform/sim/sim.c`).

## Radio model

| Effect | How it is modelled |
|---|---|
| Time on air | A frame occupies the channel for `lora_airtime_us()` (SF7, BW 125 kHz: 12-byte HELLO ~41 ms, `msg N` ~46 ms) |
| Range | `link[from][to]`: in range or not, RSSI, SNR |
| Collisions | Two frames that overlap in time at a receiver are both lost there (no capture effect). Covers hidden nodes |
| Half duplex | A transmitting node hears nothing; starting a transmission aborts a frame being received |
| Random loss | Per link, in per mille (fading, noise) |
| Node failure | A switched-off node is silent and deaf; its state is kept (like going out of range) |

There is no listen-before-talk (CAD) yet, as in the firmware. Time runs in 1 ms steps and every run is deterministic for a given seed.

## Running

```powershell
.\platform\sim\build_sim.ps1
.\platform\sim\mesh_sim.exe line 600
.\platform\sim\mesh_sim.exe ring 600 1 0 60 6 1000
```

Arguments: `<scenario> [seconds] [seed] [loss_permille] [period_s] [ttl] [backoff_max_ms]`. Defaults: 600 s, seed 1, no loss, a message every 10 s, TTL 3, backoff 50..1000 ms (the firmware defaults).

| Scenario | Topology |
|---|---|
| `line` | 5 nodes in a line |
| `ring` | 6 nodes in a ring (two paths, loops) |
| `grid` | 3 × 3 grid, the centre node fails half way |
| `dense` | 8 nodes, all in range of each other |
| `hidden` | A - B - C, A and C cannot hear each other |

The output shows per node: own messages, forwards, HELLOs, frames received, lost to collision / half duplex / random loss, duplicates, duty-cycle waits, forwards lost to a full queue, neighbors; then a delivery matrix (% of each sender's messages that reached each receiver) and the neighbor tables.

## Findings (seed 1, 600 s)

1. **TTL limits reach.** In `line` with TTL 3, node 0101 never reaches 0105 (4 hops): 0 %. With TTL 4 it does. TTL must be at least the network diameter.
2. **The relay in the middle runs out of airtime.** In `line` with a message every 10 s, the centre node forwards everyone's traffic and hits the 1 % duty-cycle limit: 90 duty waits, 61 forwards lost to a full queue, and only 15 of its own 55 messages sent. With a message every 30 s (`line 600 1 0 30 4`) there are no duty waits. Capacity of a flooding mesh is set by its busiest relay.
3. **Broadcast storm.** In `dense` (8 nodes in one room) every node forwards every message: ~125 forwards per node for ~20 own messages, ~290 collisions at each node, worst pair 40 %. Flooding does not scale in dense networks. Fix: skip the forward when the same message was already heard from enough neighbors ("counter-based flooding").
4. **Two paths can be worse than one.** In a ring, the two copies of a message travel with similar random delays and often reach the far node at the same moment and collide. With sparse traffic (one message per minute) the far node got 53 % with backoff 50..300 ms and 100 % with 50..1000 ms (test `test_ring_copies_meet_and_collide`). A wider backoff costs latency (up to 1 s per hop), so it is a trade-off; listen-before-talk (CAD) would help too. **Decision:** the default backoff was changed from 50..300 to 50..1000 ms; findings 1-3, 5 and 6 above were measured with the old 300 ms. Check over 5 seeds, 1200 s each, TTL 6 (average delivery / average worst pair):

| Scenario, message period | 50..300 ms | 50..1000 ms |
|---|---|---|
| ring, 10 s | 83.0 % / 47.1 % | 89.1 % / 59.8 % |
| ring, 60 s | 84.2 % / 51.0 % | 87.8 % / 69.0 % |
| line, 10 s | 79.7 % / 52.4 % | 88.4 % / 69.0 % |
| line, 60 s | 81.5 % / 56.0 % | 82.4 % / 55.0 % |
| dense, 10 s | 68.2 % / 33.0 % | 72.5 % / 38.6 % |
| dense, 60 s | 69.6 % / 55.0 % | 62.7 % / 43.0 % |

Better in most cases, worse in the dense network with rare messages, and single runs vary by several percent, so one seed is not enough to compare settings. A wider backoff alone does not fix collisions; listen-before-talk is the next step.

**Priority fix (2 Dec).** The numbers above were measured while a forward that waited for duty-cycle budget could be overtaken by the node's own message or HELLO (a regression from the HELLO change). After the fix, a due frame keeps its turn. Same check (5 seeds, 1200 s, TTL 6), with the fix; the 60 s rows do not change, because at that traffic no node waits for the duty cycle:

| Scenario, message period | 50..300 ms | 50..1000 ms |
|---|---|---|
| ring, 10 s | 90.6 % / 68.9 % | 93.3 % / 79.3 % |
| line, 10 s | 85.3 % / 69.2 % | 91.7 % / 80.4 % |
| dense, 10 s | 65.1 % / 27.8 % | 74.7 % / 46.1 % |

The 50..1000 ms default is still the better choice. Test: `test_blocked_forward_keeps_its_turn` in `tests/test_mesh_app.c`.
5. **Hidden nodes.** In `hidden`, A and C cannot hear each other and collide at B (26 collisions in 10 min); delivery still ~95 % because traffic is light.
6. **Link loss compounds per hop.** With 10 % random loss per link (`line 600 1 100 30 4`), delivery over 4 hops drops to 30-55 % (both ends of the line). Flooding has no retransmission: this is what ACK and retries are for.

## Tests

`tests/test_sim.c` checks the radio model (a single frame, hidden-node collision, partial overlap, half duplex, random loss, switched-off node, RSSI reaching the neighbor table) and mesh scenarios: the TTL limit in a line, a ring where each node forwards each message at most once, the ring collision effect above, a relay that fails and comes back (neighbors expire, delivery stops and resumes), and the same seed giving the same result.

## Next steps

- Listen-before-talk with the SX1276 CAD, then measure finding 4 and 5 again.
- Counter-based flooding against the broadcast storm (finding 3).
- ACK and retries for addressed messages (finding 6).
- Use the neighbor table: do not forward when all neighbors already have the message.
