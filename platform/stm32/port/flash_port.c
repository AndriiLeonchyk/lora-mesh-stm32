/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#include "flash_port.h"

#include <stddef.h>

#include "main.h"

/* From the linker script: where the initial values of .data are stored in
 * flash, and the size of .data. Code + constants end before this point
 * plus that size. */
extern uint32_t _sidata;
extern uint32_t _sdata;
extern uint32_t _edata;

static uint32_t port_read_word(void *ctx, uint32_t addr)
{
    (void)ctx;
    return *(const volatile uint32_t *)(uintptr_t)addr;
}

static int port_program_word(void *ctx, uint32_t addr, uint32_t value)
{
    (void)ctx;
    HAL_FLASH_Unlock();
    HAL_StatusTypeDef st = HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD, addr, value);
    HAL_FLASH_Lock();
    return (st == HAL_OK) ? 0 : -1;
}

static int port_erase_page(void *ctx, uint32_t addr)
{
    (void)ctx;
    FLASH_EraseInitTypeDef erase = { 0 };
    uint32_t page_error = 0;
    erase.TypeErase = FLASH_TYPEERASE_PAGES;
    erase.PageAddress = addr;
    erase.NbPages = 1;
    HAL_FLASH_Unlock();
    HAL_StatusTypeDef st = HAL_FLASHEx_Erase(&erase, &page_error);
    HAL_FLASH_Lock();
    return (st == HAL_OK) ? 0 : -1;
}

static const flash_ops_t ops = {
    .ctx          = NULL,
    .read_word    = port_read_word,
    .program_word = port_program_word,
    .erase_page   = port_erase_page,
};

const flash_ops_t *flash_port_ops(void)
{
    return &ops;
}

int flash_port_data_area_free(void)
{
    uint32_t image_end = (uint32_t)(uintptr_t)&_sidata +
                         ((uint32_t)(uintptr_t)&_edata - (uint32_t)(uintptr_t)&_sdata);
    return image_end <= FLASH_PORT_DATA_START;
}
