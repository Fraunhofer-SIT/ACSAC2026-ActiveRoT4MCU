//
// Created by lorych on 02.12.24.
//

#ifndef FLASH_DRIVER_H
#define FLASH_DRIVER_H

#include <stddef.h>

#include "stdint.h"

int eraseFlashSections(uint8_t *sectionStart, uint32_t size);
int writeArrayIntoFlash(const uint8_t *buffer, size_t size, const uint8_t *address);

#endif //FLASH_DRIVER_H
