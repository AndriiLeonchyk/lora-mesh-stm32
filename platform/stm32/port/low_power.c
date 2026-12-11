/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#include "low_power.h"

#include "main.h"
#include "sx1276_port.h"

#define PERMILLE 1000u

/* 1: keep the debug interface clocked in Sleep mode, so the ST-Link can
 * still connect and flash while the CPU sleeps. Costs some current: set
 * to 0 for a current measurement (then flash with "Connect under reset"
 * in STM32CubeProgrammer). */
#define LOW_POWER_DEBUG_IN_SLEEP 1

static uint32_t wake_stamp;          /* cycle count when the CPU last woke up */
static uint64_t awake_cycles;        /* awake time since the last report */
static uint32_t report_ms;           /* HAL_GetTick() of the last report */

void low_power_init(void)
{
    /* DWT->CYCCNT counts CPU clock cycles (72 MHz: wraps after ~60 s; only
     * short differences are used, so the wrap does not matter). */
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
    wake_stamp = DWT->CYCCNT;
    awake_cycles = 0;
    report_ms = HAL_GetTick();
#if LOW_POWER_DEBUG_IN_SLEEP
    DBGMCU->CR |= DBGMCU_CR_DBG_SLEEP;
#endif
}

void low_power_idle(void)
{
    /* Interrupts off between the check and WFI: if DIO0 fires right after
     * the check, its interrupt stays pending, and a pending interrupt ends
     * WFI at once even with interrupts masked. Without this, the event
     * could arrive just before WFI and wait for the next SysTick. */
    __disable_irq();
    awake_cycles += (uint32_t)(DWT->CYCCNT - wake_stamp);
    if (!sx1276_port_dio0_flag()) {
        __WFI();
    }
    wake_stamp = DWT->CYCCNT;
    __enable_irq();                  /* the waiting interrupt runs here */
}

uint32_t low_power_busy_permille(void)
{
    uint32_t now = HAL_GetTick();
    uint32_t elapsed_ms = now - report_ms;
    uint64_t total = (uint64_t)elapsed_ms * (SystemCoreClock / 1000u);
    uint32_t result = (total == 0u) ? PERMILLE
                    : (uint32_t)((awake_cycles * PERMILLE) / total);
    awake_cycles = 0;
    report_ms = now;
    return (result > PERMILLE) ? PERMILLE : result;
}
