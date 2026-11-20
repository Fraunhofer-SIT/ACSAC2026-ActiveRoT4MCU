//
// Created by lorych on 17.03.26.
//

#include "../Inc/uart_handler.h"

#include <stddef.h>
#include <stdint.h>

#include "app-fw-update.h"
#include "cobs.h"
#include "main.h"
#include "stm32l4xx_hal.h"
#include "stm32l476xx.h"
#include "stm32l4xx_hal_uart.h"
#include "transition_handler.h"
#include "config/eval-config.h"
#include "cycle-measurements.h"

static uint8_t uart_rx_dma_buf[UART_RX_DMA_BUF_SIZE];

// Accumulator for one COBS-encoded frame
static uint8_t cobs_frame_buf[COBS_FRAME_BUF_SIZE];
static size_t  cobs_frame_len = 0;

// Buffer for decoded payload
static uint8_t cobs_decoded_buf[COBS_DECODED_BUF_SIZE];
static size_t  cobs_decoded_len = 0;

UART_HandleTypeDef huart2;
DMA_HandleTypeDef hdma_usart2_rx;

uint16_t full_frame_size = 0;

/**
  * Enable DMA controller clock
  */
void MX_DMA_Init(void)
{

    /* DMA controller clock enable */
    __HAL_RCC_DMA1_CLK_ENABLE();

    /* DMA interrupt init */
    /* DMA1_Channel6_IRQn interrupt configuration */
    HAL_NVIC_SetPriority(DMA1_Channel6_IRQn, 0, 0);
    HAL_NVIC_EnableIRQ(DMA1_Channel6_IRQn);

}

/**
  * @brief USART2 Initialization Function
  * @param None
  * @retval None
  */
void MX_USART2_UART_Init(void)
{

  /* USER CODE BEGIN USART2_Init 0 */

  /* USER CODE END USART2_Init 0 */

  /* USER CODE BEGIN USART2_Init 1 */

  /* USER CODE END USART2_Init 1 */
  huart2.Instance = USART2;
  huart2.Init.BaudRate = 115200;
  huart2.Init.WordLength = UART_WORDLENGTH_8B;
  huart2.Init.StopBits = UART_STOPBITS_1;
  huart2.Init.Parity = UART_PARITY_NONE;
  huart2.Init.Mode = UART_MODE_TX_RX;
  huart2.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  huart2.Init.OverSampling = UART_OVERSAMPLING_16;
  huart2.Init.OneBitSampling = UART_ONE_BIT_SAMPLE_DISABLE;
  huart2.AdvancedInit.AdvFeatureInit = UART_ADVFEATURE_NO_INIT;
  if (HAL_UART_Init(&huart2) != HAL_OK)
  {
    Error_Handler();
  }

  // ---- DMA for USART2_RX ----
  hdma_usart2_rx.Instance = DMA1_Channel6;          // Channel, not Stream

  // DMAMUX request (example; confirm with RM or CubeMX: should be USART2_RX)
  hdma_usart2_rx.Init.Request             = DMA_REQUEST_2;
  hdma_usart2_rx.Init.Direction           = DMA_PERIPH_TO_MEMORY;
  hdma_usart2_rx.Init.PeriphInc           = DMA_PINC_DISABLE;
  hdma_usart2_rx.Init.MemInc              = DMA_MINC_ENABLE;
  hdma_usart2_rx.Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;
  hdma_usart2_rx.Init.MemDataAlignment    = DMA_MDATAALIGN_BYTE;
  hdma_usart2_rx.Init.Mode                = DMA_NORMAL;
  hdma_usart2_rx.Init.Priority            = DMA_PRIORITY_LOW;

  if (HAL_DMA_Init(&hdma_usart2_rx) != HAL_OK) {
    Error_Handler();
  }

  __HAL_LINKDMA(&huart2, hdmarx, hdma_usart2_rx);

  // Start Receive-to-IDLE DMA
  if (HAL_UARTEx_ReceiveToIdle_DMA(&huart2,
                                   uart_rx_dma_buf,
                                   UART_RX_DMA_BUF_SIZE) != HAL_OK) {
    Error_Handler();
                                   }

  __HAL_DMA_ENABLE_IT(&hdma_usart2_rx, DMA_IT_TC);
  //__HAL_DMA_ENABLE_IT(&hdma_usart2_rx, DMA_IT_HT);

  // NVIC for USART2 itself
  HAL_NVIC_SetPriority(USART2_IRQn, 0, 1);
  HAL_NVIC_EnableIRQ(USART2_IRQn);

}

/**
  * @brief This function handles DMA1 channel6 global interrupt.
  */
void DMA1_Channel6_IRQHandler(void)
{
    /* USER CODE BEGIN DMA1_Channel6_IRQn 0 */

    /* USER CODE END DMA1_Channel6_IRQn 0 */
    HAL_DMA_IRQHandler(&hdma_usart2_rx);
    /* USER CODE BEGIN DMA1_Channel6_IRQn 1 */

    /* USER CODE END DMA1_Channel6_IRQn 1 */
}

// Example worker: decode COBS message, process it, then finish.
void arot_uart_worker(uint8_t* data, uint16_t size)
{
#if defined(MEASURE_UART_SCREENING_CYCLES)
  isr_cycles_task_start = DWT->CYCCNT;
#endif

  // process message in bootloader context (privileged, Thread mode)
  on_uart_packet_received(uart_rx_dma_buf, full_frame_size-1);
  full_frame_size = 0; // reset after processing

#if defined(MEASURE_UART_SCREENING_CYCLES)
  isr_cycles_task_end = DWT->CYCCNT;
#endif

  // when done, return to previous context (app main or app IRQ)
  __asm volatile("svc %0\n b .\n" :: "I"(SVC_AROT_WORK_DONE) : "memory");
  while (1) {}
}



void HAL_UARTEx_RxEventCallback(UART_HandleTypeDef *huart, uint16_t size)
{
  if (huart->Instance != USART2) {
    return;
  }

  // full frame received
  if (uart_rx_dma_buf[size-1] == 0) {
    full_frame_size = size;
  }

  // On some HAL versions you must rearm ReceiveToIdle here:
  HAL_UARTEx_ReceiveToIdle_DMA(&huart2, uart_rx_dma_buf, UART_RX_DMA_BUF_SIZE);
}

size_t strlen(const char *str) {
  size_t len = 0;
  while (*str++) len++;
  return len;
}

void uart_transmit_cobs_string(const char* str) {
  size_t len = strlen(str);
#define MSG_DATA_DEBUG   0x20
#define PRINTF_WRITE_MAX_SIZE 256
  uint8_t buffer[PRINTF_WRITE_MAX_SIZE];
  size_t size;

  buffer[0] = MSG_DATA_DEBUG;
  cobs_status_t ret = cobs_encode((uint8_t*) str, len, buffer+1, &size, PRINTF_WRITE_MAX_SIZE -1);
  size++; // for MSG_DATA_DEBUG
  buffer[size] = 0;
  size++; // for 0 byte

  HAL_UART_Transmit(&huart2, buffer, size, 10);
  // return # of bytes written - as best we can tell
}

void uart_transmit_data(uint8_t* data, uint16_t size) {
  HAL_UART_Transmit(&huart2, data, size, 10);
}