//
// Created by lorych on 17.03.26.
//

#ifndef ACTIVE_ROT_UART_HANDLER_H
#define ACTIVE_ROT_UART_HANDLER_H

#define UART_RX_DMA_BUF_SIZE    300    // chunk size from DMA
#define COBS_FRAME_BUF_SIZE     300   // max encoded frame size
#define COBS_DECODED_BUF_SIZE   300   // max decoded frame size
// Assembly buffer for frame reassembly: holds frames queued while the worker
// is busy plus the frame currently being assembled across RX events. Sized to
// buffer two maximum-size frames.
#define UART_RX_ACCUM_BUF_SIZE  (2 * COBS_FRAME_BUF_SIZE)
#include <stdint.h>

void MX_DMA_Init(void);

void MX_USART2_UART_Init(void);

void DMA1_Channel6_IRQHandler(void);

void process_uart_message(uint16_t Size);

void uart_transmit_data(uint8_t* data, uint16_t size);

void uart_transmit_cobs_string(const char* str);

void arot_uart_worker(uint8_t* data, uint16_t size);

#endif //ACTIVE_ROT_UART_HANDLER_H