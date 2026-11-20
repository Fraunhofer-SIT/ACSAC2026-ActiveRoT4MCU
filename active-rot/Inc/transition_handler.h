//
// Created by lorych on 16.03.26.
//

#ifndef ACTIVE_ROT_TRANSITION_HANDLER_H
#define ACTIVE_ROT_TRANSITION_HANDLER_H

/**
 * This transiton handler is responsible for all transitions between app and ARoT.
 * Including interrupts, which can be handled by an unprivileged app handler if possible.
 * It tracks system state and saves contexts of interrupted contexts, so they can be continued later.
 */

#include <stdint.h>

// SVC numbers
#define SVC_APP_IRQ_RETURN   0
#define SVC_AROT_WORK_DONE   1
#define SVC_WRITE_USART2     2

void Forwarded_IRQHandler();

void SVC_Handler();

void boot_app(void);

void SysTick_Handler_with_AppIRQTimeout(void);

uint32_t build_arot_worker_stack_frame(uint32_t interrupted_psp, uint32_t interrupted_exc_ret, void (*worker)(uint8_t* data, uint16_t size), uint8_t* data, uint16_t size);

#endif //ACTIVE_ROT_TRANSITION_HANDLER_H