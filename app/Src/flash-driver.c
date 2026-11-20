//
// Created by lorych on 13.11.24.
//

#include "flash-driver.h"
#include <config/addresses/chip.h>

#include "stm32l4xx_hal.h"
#include "stm32l4xx_hal_def.h"
#include "stm32l4xx_hal_flash.h"

int eraseFlashSections(uint8_t *sectionStart, uint32_t size) {
    HAL_StatusTypeDef halStatusTypeDef;
    halStatusTypeDef = HAL_FLASH_Unlock();
    if (halStatusTypeDef != HAL_OK)
        return 1;
    halStatusTypeDef = FLASH_WaitForLastOperation(1000);
    if (halStatusTypeDef != HAL_OK)
        return 1;
    uint8_t *sectionEnd = sectionStart + size;
    uint32_t startPage = ((uint32_t) sectionStart - CHIP_FLASH_START - (
                              (uint32_t) sectionStart % CHIP_FLASH_SECTION_SIZE)) / CHIP_FLASH_SECTION_SIZE;
    uint32_t endPage = ((uint32_t) sectionEnd - 1 - CHIP_FLASH_START - (
                            ((uint32_t) sectionEnd - 1) % CHIP_FLASH_SECTION_SIZE)) / CHIP_FLASH_SECTION_SIZE;
    uint32_t error;
    if (startPage <= 255 && endPage <= 255) {
        //erase from page 1
        FLASH_EraseInitTypeDef eraseInitTypeDef = {
            FLASH_TYPEERASE_PAGES, FLASH_BANK_1, startPage, 1 + endPage - startPage
        };
        halStatusTypeDef = HAL_FLASHEx_Erase(&eraseInitTypeDef, &error);
        if (halStatusTypeDef != HAL_OK)
            return 1;
    } else if (startPage > 255 && endPage > 255) {
        //erase from page 2
        // i minus 255 because pages on bank 2 start with 0 (not 255)
        FLASH_EraseInitTypeDef eraseInitTypeDef = {
            FLASH_TYPEERASE_PAGES, FLASH_BANK_2, startPage, 1 + endPage - startPage
        };
        halStatusTypeDef = HAL_FLASHEx_Erase(&eraseInitTypeDef, &error);
        if (halStatusTypeDef != HAL_OK)
            return 1;
    } else {
        // startPage is on FLash Bank 1, endPage on Flash Bank 2
        FLASH_EraseInitTypeDef eraseInitTypeDef = {FLASH_TYPEERASE_PAGES, FLASH_BANK_1, startPage, 1 + startPage - 255};
        halStatusTypeDef = HAL_FLASHEx_Erase(&eraseInitTypeDef, &error);
        if (halStatusTypeDef != HAL_OK)
            return 1;
        FLASH_EraseInitTypeDef eraseInitTypeDef2 = {FLASH_TYPEERASE_PAGES, FLASH_BANK_2, 256, endPage - 255};
        halStatusTypeDef = HAL_FLASHEx_Erase(&eraseInitTypeDef2, &error);
        if (halStatusTypeDef != HAL_OK)
            return 1;
    }

    halStatusTypeDef = HAL_FLASH_Lock();
    if (halStatusTypeDef == HAL_OK)
        return 0;
    else
        return 1;
}

int writeArrayIntoFlash(const uint8_t *buffer, size_t size, const uint8_t *address) {
    HAL_StatusTypeDef halStatusTypeDef;
    halStatusTypeDef = HAL_FLASH_Unlock();
    if (halStatusTypeDef != HAL_OK)
        return 1;
    for (uint32_t i = 0; i < size; i += 8) {
        uint64_t dw = 0U;
        if (i + 8 <= size) {
            //page was just erased, no need to check for current content
            for (uint32_t j = 0; j < 8; j++) {
                dw += ((uint64_t) buffer[j + i]) << j * 8U;
            }
        } else {
            //page was just erased, no need to check for current content
            for (uint32_t j = 0; j < size - i; j++) {
                dw += ((uint64_t) buffer[j + i]) << j * 8U;
            }
            for (uint32_t j = size - i; j < 8; j++) {
                dw += ((uint64_t) 0xFF) << j * 8U;
            }
        }
        halStatusTypeDef = HAL_FLASH_Program(FLASH_TYPEPROGRAM_DOUBLEWORD, (uint32_t) address + i, dw);
        if (halStatusTypeDef != HAL_OK)
            return 1;
    }
    halStatusTypeDef = HAL_FLASH_Lock();
    if (halStatusTypeDef != HAL_OK)
        return 1;
    return 0;
}