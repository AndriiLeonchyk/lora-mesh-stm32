/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#ifndef SX1276_PORT_H
#define SX1276_PORT_H

/* STM32 (Blue Pill) implementation of the SX1276 driver's platform
 * functions: SPI1, NSS = PA4, RESET = PB0, delays from HAL_Delay. */

#include "sx1276.h"

const sx1276_hal_t *sx1276_port_hal(void);

/* DIO0 handling. Call sx1276_port_dio0_isr() from the EXTI callback;
 * the main loop calls sx1276_port_dio0_pending(), which returns 1 once
 * per interrupt (and clears the flag), or while the DIO0 pin is still high. */
void sx1276_port_dio0_isr(void);
int sx1276_port_dio0_pending(void);

/* 1 if the DIO0 interrupt flag is set. Does not clear it (for the idle
 * check in low_power.c, called with interrupts off). */
int sx1276_port_dio0_flag(void);

#endif /* SX1276_PORT_H */
