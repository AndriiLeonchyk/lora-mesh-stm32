/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#include "boot_counter.h"

#include <stddef.h>

#include "main.h"

#define BOOT_PAGE_ADDR   0x0800FC00u   /* last 1 KB page of a 64 KB device */
#define BOOT_PAGE_SIZE   0x400u
#define BOOT_SLOTS       (BOOT_PAGE_SIZE / sizeof(uint32_t))
#define ERASED_WORD      0xFFFFFFFFu

/* From the linker script: where the initial values of .data are stored in
 * flash, and the size of .data. Code + constants end before this point
 * plus that size, which must stay below the counter page. */
extern uint32_t _sidata;
extern uint32_t _sdata;
extern uint32_t _edata;

int boot_counter_next(uint32_t *value)
{
    if (value == NULL) {
        return BOOT_COUNTER_ERR_FLASH;
    }
    uint32_t image_end = (uint32_t)(uintptr_t)&_sidata +
                         ((uint32_t)(uintptr_t)&_edata - (uint32_t)(uintptr_t)&_sdata);
    if (image_end > BOOT_PAGE_ADDR) {
        return BOOT_COUNTER_ERR_OVERLAP;
    }

    /* The newest value is in the last programmed slot. */
    const volatile uint32_t *page = (const volatile uint32_t *)BOOT_PAGE_ADDR;
    uint32_t slot = 0;
    uint32_t current = 0;
    while (slot < BOOT_SLOTS && page[slot] != ERASED_WORD) {
        current = page[slot];
        slot++;
    }
    uint32_t next = current + 1u;

    HAL_FLASH_Unlock();
    HAL_StatusTypeDef st = HAL_OK;
    if (slot >= BOOT_SLOTS) {
        /* Page full: erase it and start again from slot 0. */
        FLASH_EraseInitTypeDef erase = { 0 };
        uint32_t page_error = 0;
        erase.TypeErase = FLASH_TYPEERASE_PAGES;
        erase.PageAddress = BOOT_PAGE_ADDR;
        erase.NbPages = 1;
        st = HAL_FLASHEx_Erase(&erase, &page_error);
        slot = 0;
    }
    if (st == HAL_OK) {
        st = HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD, BOOT_PAGE_ADDR + slot * sizeof(uint32_t), next);
    }
    HAL_FLASH_Lock();

    if (st != HAL_OK || page[slot] != next) {
        return BOOT_COUNTER_ERR_FLASH;
    }
    *value = next;
    return BOOT_COUNTER_OK;
}
