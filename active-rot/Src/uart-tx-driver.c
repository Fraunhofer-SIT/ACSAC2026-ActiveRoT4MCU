//
// Created by lorych on 07.05.26.
//

#include "../Inc/uart-tx-driver.h"
#include "stm32l4xx_hal.h"
#include <stdbool.h>
#include <stdint.h>

#include "cobs.h"
#include "cycle-measurements.h"
#include "config/eval-config.h"
#include "transition_handler.h"
#include "config/addresses/conf-addr.h"
//#include "uart_handler.h"

extern UART_HandleTypeDef huart2;

bool UART2_Write_Privileged_Blocking(const uint8_t *data, uint16_t len)
{
    for (uint16_t i = 0; i < len; i++) {
        while ((USART2->ISR & USART_ISR_TXE) == 0U) { }
        USART2->TDR = data[i];
    }
    while ((USART2->ISR & USART_ISR_TC) == 0U) { }
    USART2->ICR = USART_ICR_TCCF;
    return true;
}

bool send_usart2(uint8_t* data, uint16_t size) {
#if defined(MEASURE_SERVICE_CALL_CYCLES)
    isr_cycles_task_start = DWT->CYCCNT;
#endif

    // verify that data is in unprivileged memory (App may pass a pointer to privileged memory here)
    if (!(((uint32_t) data >= APP_RAM_START && (uint32_t) data + size <= APP_RAM_END) ||
        ((uint32_t) data >= APP_CODE_START && (uint32_t) data + size <= APP_CODE_END))
        || size >= 128) {
        goto exit;
    }

#define MSG_DATA_DEBUG   0x20
#define PRINTF_WRITE_MAX_SIZE 256
    uint8_t buffer[PRINTF_WRITE_MAX_SIZE];
    size_t cobs_size;

    buffer[0] = MSG_DATA_DEBUG;
    cobs_encode((uint8_t*) data, size, buffer+1, &cobs_size, PRINTF_WRITE_MAX_SIZE -1);
    cobs_size++; // for MSG_DATA_DEBUG
    buffer[cobs_size] = 0;
    cobs_size++; // for 0 byte

    //uart_transmit_cobs_string("Test \n");
    UART2_Write_Privileged_Blocking(buffer, cobs_size);
#if defined(MEASURE_SERVICE_CALL_CYCLES)
    isr_cycles_task_end = DWT->CYCCNT;
#endif

    exit:
    // when done, return to previous context (app main or app IRQ)
    __asm volatile("svc %0\n b .\n" :: "I"(SVC_AROT_WORK_DONE) : "memory");
    while (1) {}
}