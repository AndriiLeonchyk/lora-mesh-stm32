/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#ifndef LOW_POWER_H
#define LOW_POWER_H

/* Sleep between events instead of spinning in the main loop.
 *
 * Before: the main loop ran all the time and asked "anything new?" again
 * and again, so the CPU never rested. Now, when a pass of the loop has
 * nothing left to do, the CPU stops in Sleep mode (WFI, "wait for
 * interrupt") until the next interrupt:
 *   - DIO0 from the radio (packet received / sent), EXTI1;
 *   - SysTick, once per millisecond (timers: send period, TX timeout).
 * Peripherals and RAM keep running, so nothing else changes.
 *
 * This is the first step. Stop mode (clocks off, wake-up by the RTC alarm
 * or DIO0) saves much more, see docs/power.md.
 *
 * The time the CPU is awake is measured with the DWT cycle counter, so
 * the effect can be seen in the log ("CPU busy x.x %"). */

#include <stdint.h>

/* Starts the cycle counter used for the busy measurement. */
void low_power_init(void);

/* Sleeps until the next interrupt, unless a DIO0 event is already
 * waiting. Call at the end of a main loop pass. */
void low_power_idle(void);

/* Share of time the CPU was awake since the previous call, in 0.1 %
 * (1000 = never slept). */
uint32_t low_power_busy_permille(void);

#endif /* LOW_POWER_H */
