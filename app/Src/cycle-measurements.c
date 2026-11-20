//
// Created by lorych on 12.05.26.
//

#include "cycle-measurements.h"

#include <stdio.h>

#if defined(MEASURE_INTERRUPT_DELEGATION_CYCLES) || defined(MEASURE_SERVICE_CALL_CYCLES) || defined(MEASURE_UART_SCREENING_CYCLES) || defined(MEASURE_TICK_CYCLES)
volatile cycle_measurement_t isr_cycles_array[100] = {0};
volatile uint32_t isr_cycles_offset = 0;
volatile uint32_t isr_cycles_start = 0;
volatile uint32_t isr_cycles_end = 0;
volatile uint32_t isr_cycles_task_start = 0;
volatile uint32_t isr_cycles_task_end = 0;

void send_cycles() {
    for (uint32_t i = 0; i < isr_cycles_offset; i+=8) {
        printf("ISR Cycles: Index %lu: Cycles %lu, Task Cycles %lu \n",
            i/8, isr_cycles_array[i/8].setup_cycles, isr_cycles_array[i/8].task_cycles);
    }
}
#endif