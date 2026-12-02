# Hardware

## Components

- 2 × STM32F103C8T6 "Blue Pill" board (8 MHz crystal, runs at 72 MHz)
- ST-Link V2 programmer (SWD)
- 2 × HopeRF RFM95W-868 (SX1276) LoRa module, 868 MHz
- 2 × 868 MHz antenna (a quarter-wave wire of about 8.2 cm works for bench tests)
- Adapter boards for the RFM95W (2 mm pitch, SMD module)
- Planned for the receiver node: 1602 LCD with an I2C backpack (PCF8574T), RGB LED

## Programming (ST-Link V2, SWD)

| ST-Link V2 | Blue Pill | Note |
|---|---|---|
| 3.3V | 3.3 | Powers the board while programming |
| SWDIO | DIO (PA13) | |
| SWCLK | DCLK (PA14) | |
| GND | GND | |

In STM32CubeMX, **SYS → Debug** must stay set to **Serial Wire**, otherwise
the firmware turns off the SWD pins. If the programmer cannot connect
("Unable to get core ID"), lower the SWD frequency to 480 kHz and connect
in **Under reset** mode while holding the RESET button.

## Pinout

All pins below are configured in `platform/stm32/blink/blink.ioc`.

### Radio (RFM95W over SPI1)

| RFM95W | Blue Pill | Note |
|---|---|---|
| 3.3V | 3.3V | Power (3.3 V only) |
| GND | GND | |
| SCK | PA5 | SPI1 SCK |
| MISO | PA6 | SPI1 MISO |
| MOSI | PA7 | SPI1 MOSI |
| NSS | PA4 | Chip select, software controlled, high (inactive) at start |
| RESET | PB0 | Output, high at start (module not in reset) |
| DIO0 | PB1 | EXTI1, rising edge, pull-down: TX done / RX done interrupt |

SPI1: master, mode 0 (CPOL 0, CPHA 0), MSB first, 8-bit, prescaler 16 = 4.5 Mbit/s.

### Other pins

| Function | Pin | Note |
|---|---|---|
| On-board LED | PC13 | Active low (LED is on when the pin is 0) |
| UART TX (debug log) | PA9 | USART1, 115200 8N1 |
| UART RX | PA10 | USART1 |
| 8 MHz crystal | PD0 / PD1 | HSE, PLL ×9 = 72 MHz |
| LCD I2C SCL (planned) | PB6 | I2C1, 1602 LCD + PCF8574T, address 0x27, LCD powered from 5V |
| LCD I2C SDA (planned) | PB7 | I2C1 |
| RGB LED (planned) | to be chosen | Timer PWM pins, one resistor per color |

## Clock

HSE 8 MHz → PLL ×9 → SYSCLK 72 MHz. AHB 72 MHz, APB1 36 MHz (/2), APB2 72 MHz, Flash latency 2.

## Notes

- Never power the radio without an antenna connected.
- Use low TX power (about 10-13 dBm) on the bench.
- A 100 nF capacitor close to the module power pins is recommended.
- First hardware check: read `RegVersion` (0x42), the expected value is 0x12.
- Default channel is **868.1 MHz**, fully inside the 868.0-868.6 MHz sub-band
  (1 % duty cycle). A 125 kHz signal centred on exactly 868.0 MHz would
  spill below the sub-band edge.
- Duty cycle: a short ping (about 10 bytes) takes about 40 ms on air at SF7,
  so it may be sent at most every 4 s; the test firmware uses 5 s. Check
  other payloads and spreading factors with `tools/lora_airtime.py`.
- `0xFF` / `0x00` from any register usually means a wiring problem, not a
  driver bug (see the troubleshooting section below).

## Bring-up log and troubleshooting

Problems met while bringing up the first nodes, how they were found and fixed.

### ST-Link cannot connect: "Unable to get core ID"

- **Symptom:** STM32CubeProgrammer sees the target voltage (3.26 V) but reports
  "Unable to get core ID / No STM32 target found".
- **Fix:** reseat the SWDIO, SWCLK and GND wires, lower the SWD frequency
  to 480 kHz and connect in **Under reset** mode while holding the RESET button.
- **Prevention:** keep **SYS → Debug = Serial Wire** in STM32CubeMX, so the
  firmware never disables the SWD pins.

### Programming fails on a running or empty board

Seen on one of the two Blue Pills after many reflashes; the log messages
and what fixed each of them:

| STM32CubeProgrammer message | Cause | Fix |
|---|---|---|
| `failed to erase memory` (Mode: Normal) | the old firmware was running and got in the way | Mode **Under reset**, then **Full chip erase** before programming |
| `failed to download Sector[0]`, then `The core is locked up` | the flash was erased but the write failed; with an empty flash the core locks up, which makes the next connect harder | connect the **NRST** line (see below) and program again; check for `Download verified successfully` |
| `Unable to get core ID` / `DEV_TARGET_CMD_ERR`, log says `UR connection mode is defined with the HWrst reset mode` | Reset mode **Hardware reset** selected, but the ST-Link RST pin was not wired to the board | wire RST, or use **Software reset** and hold the RESET button while clicking Connect |
| `No ST-LINK` in the serial number field | the programmer itself dropped off USB while wires were being moved | unplug and replug the ST-Link, press the refresh button |

What made programming reliable:

- A **fifth wire** from the ST-Link **RST** pin to the Blue Pill **R** (NRST)
  pin, with Mode **Under reset** and Reset mode **Hardware reset**, and SWD
  frequency **480 kHz**. The programmer then halts the core itself, even
  when the flash is empty or the firmware has crashed. On the clone ST-Link
  the RST pin sits next to SWIM; SWIM is for STM8 and must not be used.
- STM32CubeProgrammer sometimes comes back with 4000 kHz / Hardware reset
  after a restart; check the settings before every connect.
- Another way to get out of a locked-up state (not needed here): set the
  **BOOT0** jumper to 1, press RESET (the chip starts the built-in
  bootloader instead of the firmware), program, then set BOOT0 back to 0.

### Radio not detected: RegVersion reads 0xFF

- **Symptom:** the firmware reported a start-up error (LED: 3 flashes and a
  pause = `RegVersion` read as `0xFF`). It happened with both RFM95W modules,
  including one that had worked before, after the boards were moved to a
  breadboard.
- **What was checked:** solder joints looked clean and every wire passed a
  continuity test end to end. The firmware and driver were identical to the
  version that had worked, so the code was ruled out.
- **Cause:** poor contact between the Blue Pill pins and the breadboard.
  `0xFF` means MISO is not driven by the chip at all: the SPI bus did not
  reach the module, although each wire was fine on its own.
- **Fix:** connect the module directly to the Blue Pill pins with
  female-to-female jumper wires, without the breadboard. The node then
  started normally and sent a `ping` packet every 2 s (LED toggling on every
  TxDone interrupt, which also confirms the DIO0 line).
- **Lessons:**
  - Test continuity from the **module pad to the MCU pin itself**, not to the
    end of a wire or a breadboard hole: the contact inside the breadboard is
    part of the circuit.
  - Cheap breadboards often do not grip square header pins well; SPI at
    4.5 Mbit/s needs reliable contacts. Prefer direct jumper wires or a
    soldered prototype board for radio nodes.
  - A diagnostic code is worth the effort: the LED error pattern pointed to
    the MISO path at once, with no UART adapter or debugger.
  - When a part that used to work fails, look for what the setups have in
    common (here the breadboard), not at the part itself.

### Two-node link test

- **Result:** the receiver's LED toggles in step with the transmitter's
  (one ping every 5 s), so packets go through the air. Boards were about
  30 cm apart, 868.1 MHz, SF7, 10 dBm.
- **Pitfall:** an earlier "receiver hears nothing" test was not valid: the
  receiver had not actually been reprogrammed (the programmer log showed
  `failed to download Sector[0]`). Always check for
  **"Download verified successfully"** before testing.
- **Robustness:** the receiver also polls `RegIrqFlags` every 100 ms, so it
  still receives if the DIO0 interrupt line is not connected.
- **First measurement over UART** (receiver log read through an Arduino Uno
  used as a USB-UART bridge: Uno RESET to GND, Blue Pill PA9 to Uno pin 1,
  common GND; 115200 baud):

  ```
  SX1276 init: status 0, RegVersion 0x12
  Role: receiver
  RX 7 B, RSSI -28 dBm, SNR 9 dB: ping 41
  RX 7 B, RSSI -27 dBm, SNR 9 dB: ping 42
  RX 7 B, RSSI -26 dBm, SNR 9 dB: ping 43
  RX 7 B, RSSI -37 dBm, SNR 8 dB: ping 44
  ```

  Boards on one desk, 10 dBm: a very strong signal (sensitivity at SF7 is
  about -123 dBm). The transmitter logged `TX done in 36 ms`, matching the
  airtime calculator.
- **Loose contacts again:** during this test the logs showed repeated
  `TX timeout`, a stream of `TX done` every 100 ms, a receiver that kept
  restarting, and `RegVersion` jumping between `0xFF`, `0x00` and `0x12`.
  The cause was a bad solder joint on the receiver's **PA7 (MOSI)**.
  Symptoms that change when wires are touched point to contacts, not code.

### Mesh firmware on two boards

Both boards run the same build. Addresses come from the chip IDs
(`0E0C` and `4501`); every boot starts from a new random msg_id.
Each node delivers the other's messages, forwards them with TTL 2 and
drops its own message when the neighbour forwards it back. With only two
nodes the forward is redundant; with three or more it carries messages
past nodes that cannot hear each other.

During the test one board showed 4 LED flashes and the other restarted
now and then (`SX1276 init` repeated, `status -3, RegVersion 0x00` on one
start, a few `TX timeout`): contacts and power again, not code.

### Encrypted mesh with HELLO over the air (1-2 Dec 2026)

Both boards ran the encrypted firmware with HELLO. What went wrong first,
and what each symptom meant:

| Symptom in the log | Cause | Fix |
|---|---|---|
| `Reset cause: POWER PIN` again and again, lines cut off | power bank switching off: a Blue Pill with the radio draws only 20-40 mA, below the power bank's "nothing is charging" limit | power each board from a USB charger or a laptop |
| `Reset cause: PIN` | RESET button or a loose ST-Link RST wire | disconnect the ST-Link after flashing |
| `TX timeout` after every frame, `RegVersion 0x00 / 0xFF` changing when a wire is touched | loose 3.3 V / GND / MISO contact, or the board powered from the ST-Link or the Arduino 3.3 V pin | own USB supply, re-solder the wires |
| `RSSI 47`, `RegOpMode 0xC8`, frames of 128-254 bytes, CRC errors in bursts, with the boards ~10 cm apart | **boards too close**: the receiver is overloaded (designed for -120 dBm, got -20 dBm), and the 10 dBm transmitter next to the other board couples into its unshielded SPI and power wires | put the boards at least 1-2 m apart; covering one module with a hand already fixed it |
| neighbor `lost` and `new neighbor` again although HELLOs arrived every 30 s | software bug: the main loop read the tick once, a HELLO received in the same pass was stamped 1 ms later, and the unsigned age wrapped to ~4 billion ms | fixed in `core/neighbor.c`, test `test_hello_stamped_after_expiry_time_is_kept` |
| `duty waits` growing after ~7 minutes | ~1.5 % airtime per node with a message every 10 s; the 1 % limiter held frames back, as designed | own message every 30 s in the firmware |

Results:

| Setup | Duration | Delivered | Signal |
|---|---|---|---|
| 5 m, one wall (log of `0E0C`) | 8 min | 48/48 from `4501`, 48/49 own echoed back | RSSI -63 to -82 dBm, SNR 9-10 dB |
| 10 m, two walls (log of `4501`, after the neighbor fix and the 30 s period) | 27 min | 54/54 from `0E0C`, 53/53 own echoed back, 53 of 54 HELLOs (link 98 %) | RSSI -77 to -101 dBm, average -84, SNR 7-12 dB |

No authentication, replay or plaintext drops, no duty-cycle waits, the
neighbor stayed in the table the whole time (`lost 0`). Only 3 frames were
lost to LoRa CRC errors.

The firmware helps with this kind of debugging: it prints `Reset cause:`
at start (POWER = supply dropped, PIN = reset pin), and after a missed
TxDone it reads `RegOpMode` and re-initialises the module if it lost its
settings (`0x00`/`0xFF` = no SPI answer, bit 7 = 0 = module was reset).

### First outdoor range test (2 Dec 2026)

Ping firmware: `4501` sends `ping N` every 5 s, `0E0C` receives and prints
`STATS` every 20 pings. SF7, BW 125 kHz, 868.1 MHz, 10 dBm, wire antennas.
The receiver stayed indoors behind a wall; the transmitter lay on the seat
of a car, powered from USB.

Before the test the receiver showed repeated numbers (`ping 4` three times)
and 7-byte packets with a garbage last byte: the transmitter's writes to
the radio FIFO were failing, so the module sent its old buffer again with
the new length. Re-seating the transmitter's SPI wires (PA7 MOSI, PA5 SCK,
PA4 NSS) fixed it; after that every ping arrived once and in order.

| Transmitter | Time | Delivered | RSSI | SNR |
|---|---|---|---|---|
| 20 m, car parked outside | 14:43-14:47 | 60/60 (3 x `STATS PDR 100.0%`), no CRC errors | -84 to -98 dBm, average -91 | 9 dB |
| driving away | 14:47:52-14:48:12 | 5/5 | -79 (passing the window) falling to -116 dBm | 9 to 2 dB |
| 200 m, car on the street | 14:48:17-14:50:12 | 11/24 (46 %), 5 more with CRC errors | -116 to -130 dBm | -9 to +4 dB |
| 400 m | after 14:50:12 | nothing received | - | - |

```
14:47:47.386 -> STATS PDR 100.0% (20/20), lost 0, dup 0, CRC 0, RSSI -92 [-98..-84] dBm, SNR 9 dB, noise -120 dBm
14:49:32.498 -> STATS PDR 57.1% (12/21), lost 9, dup 0, CRC 4, RSSI -118 [-130..-79] dBm, SNR -1 dB, noise -120 dBm
```

The noise floor stayed at -120 dBm the whole time, so the losses came from
a weak signal, not interference. At 200 m the SNR (-5 to -9 dB) was at the
SF7 demodulation limit (about -7.5 dB), which explains the mix of good
packets and CRC errors. From 20 m to 200 m the signal fell by about 35 dB,
much more than in free space (20 dB per tenfold distance): the car body,
the wall and both antennas close to the ground all add loss.

Next test, roughly in order of gain: transmitter on the dashboard or
outside the car, receiver at a window, 14 dBm, SF9/SF10, a proper 868 MHz
antenna.

### Link statistics (receiver)

Every 20 pings (about 100 s) the receiver prints one summary line:

```
STATS PDR 95.0% (19/20), lost 1, dup 0, CRC 1, RSSI -88 [-95..-80] dBm, SNR 4 dB, noise -118 dBm
```

| Field | Meaning |
|---|---|
| PDR | packet delivery ratio: unique pings received / pings sent (from the sequence numbers) |
| lost | sequence numbers that never arrived |
| dup | the same ping received again |
| CRC | packets heard but corrupted |
| RSSI | average [min..max] signal strength of received packets |
| SNR | average signal-to-noise ratio |
| noise | average RSSI between packets, sampled once a second: the channel's noise floor |

How to read it: far away, RSSI and SNR drop while the noise stays low.
Under interference the **noise floor rises**, SNR drops and **CRC errors**
appear even when RSSI is still high.

### Start-up LED codes (PC13)

| LED | Meaning | Where to look |
|---|---|---|
| 3 quick flashes at start | radio found and configured | — |
| toggles every packet | TX: packet sent (TxDone); RX: packet received | — |
| 2 flashes, pause | `RegVersion` = `0x00` | 3.3 V / GND to the module, NSS (PA4), SCK (PA5) |
| 3 flashes, pause | `RegVersion` = `0xFF` | MISO (PA6), contacts, RESET (PB0) held low |
| 4 flashes, pause | other start-up error | unstable contact, SPI error, wrong chip |
