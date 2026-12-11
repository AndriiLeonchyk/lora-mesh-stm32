# Power

A mesh node on a battery has to run for days, not hours: a code review of this project used 4-5 days as an example target for a field device with radio, GPS and indication. This page lists what the firmware does today and the next steps.

## What changed (11 Dec 2026)

Before, the main loop never stopped: it asked "anything new?" again and again, and polled the radio every 100 ms. The CPU was always running at 72 MHz.

Now (`platform/stm32/port/low_power.c`, `LOW_POWER_IDLE 1` in `main.c`):

1. **Radio events by interrupt.** DIO0 of the SX1276 (PB1, EXTI1) wakes the CPU when a packet was received or sent. The 100 ms poll is now a 1 s safety net only, in case an interrupt is lost.
2. **Sleep between events.** When a pass of the main loop has nothing to do, the CPU stops in Sleep mode (`WFI`) until the next interrupt: DIO0, or SysTick once per millisecond for the timers.
3. **No lost wake-up.** Interrupts are masked between "is a DIO0 event waiting?" and `WFI`. An interrupt that arrives in that gap stays pending, and a pending interrupt ends `WFI` at once, so the event is handled right away and not one tick later.
4. **Measured.** The DWT cycle counter measures how long the CPU is awake. The node prints `CPU busy x.x %` with its report every minute.

## How to check on the board

- Watch the `CPU busy` line in the UART log: with a message every 30 s it should be a small number.
- Measure the current: multimeter in series with the 3.3 V supply of the board, once with `LOW_POWER_IDLE 0` and once with `1`. Set `LOW_POWER_DEBUG_IN_SLEEP 0` in `low_power.c` for the measurement (it keeps the debug clock running in Sleep mode so the ST-Link can connect), and flash with "Connect under reset". Note both values in `docs/hardware.md`.

## Next steps

| Step | What it gives | What it needs |
|---|---|---|
| Stop mode instead of Sleep | Clocks off between events; the largest saving on the STM32 side | RTC alarm (LSE crystal) to wake up for the timers, re-start of the 72 MHz clock after wake-up; DIO0 already wakes through EXTI |
| Radio listens on a schedule | The SX1276 in RX all the time costs more than the MCU in Stop mode | RX duty cycle or CAD (channel activity detection) with a preamble long enough to be caught; senders and receivers must agree on the schedule |
| Battery measurement | Know the charge; send it in HELLO | Voltage divider to an ADC pin (a pin must be chosen, see `pinout.md`) |
| Low-battery mode | Stop listening and keep the last percent for the most important data instead of dying in the middle of a transmission | The battery measurement above |
| Power budget per function | Know if "4-5 days" is reachable before writing code | Current of each part (MCU, radio TX / RX / sleep, GPS) times its time per hour, then the battery capacity needed |

The last row is the order the review suggested for the whole project: first the requirement (how long, with which functions), then the numbers, then the code, and iterate when the numbers do not fit.
