//
// Created by lorych on 12.05.26.
//

#ifndef ACTIVE_ROT_CYCLE_MEASUREMENTS_H
#define ACTIVE_ROT_CYCLE_MEASUREMENTS_H
#include <stdint.h>
#include "config/eval-config.h"

#if defined(MEASURE_INTERRUPT_DELEGATION_CYCLES) || defined(MEASURE_SERVICE_CALL_CYCLES) || defined(MEASURE_UART_SCREENING_CYCLES) || defined(MEASURE_TICK_CYCLES)
typedef struct {
    uint32_t setup_cycles;
    uint32_t task_cycles;
} cycle_measurement_t;

extern volatile cycle_measurement_t isr_cycles_array[100];
extern volatile uint32_t isr_cycles_offset;
extern volatile uint32_t isr_cycles_start;
extern volatile uint32_t isr_cycles_end;
extern volatile uint32_t isr_cycles_task_start;
extern volatile uint32_t isr_cycles_task_end;

void send_cycles();
#endif

#endif //ACTIVE_ROT_CYCLE_MEASUREMENTS_H
