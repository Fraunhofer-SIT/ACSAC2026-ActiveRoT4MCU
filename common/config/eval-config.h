//
// Created by lorych on 12.05.26.
//

#ifndef ACTIVE_ROT_EVAL_CONFIG_H
#define ACTIVE_ROT_EVAL_CONFIG_H


// ONLY ACTIVATE / UNCOMMENT ONE AT ONCE, MEASUREMENTS WILL BE INVALID OTHERWISE
//#define MEASURE_INTERRUPT_DELEGATION_CYCLES
//#define MEASURE_SERVICE_CALL_CYCLES
//#define MEASURE_UART_SCREENING_CYCLES
//#define MEASURE_TICK_CYCLES

// While there is an FW Updater in the baseline, it does not work because it is overwriting its own code during update. It
// only exists for enabling code size comparisons between the ARoT + App and Baseline app versions
//#define APP_BASELINE_WITHOUT_AROT

#endif //ACTIVE_ROT_EVAL_CONFIG_H
