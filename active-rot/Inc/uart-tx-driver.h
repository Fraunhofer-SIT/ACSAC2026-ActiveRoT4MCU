//
// Created by lorych on 07.05.26.
//

#ifndef APP_UART_TX_DRIVER_H
#define APP_UART_TX_DRIVER_H
#include <stdbool.h>
#include <stdint.h>

bool send_usart2(uint8_t* data, uint16_t size);

bool UART2_Write_Privileged_Blocking(const uint8_t *data, uint16_t len);

#endif //APP_UART_TX_DRIVER_H
