//
// Created by lorych on 17.03.26.
//

#include "../Inc/uart_handler.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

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

// Frame reassembly state. RX events (idle line / transfer complete) may
// deliver an incoming frame in arbitrary fragments, so the bytes of every
// event are appended to rx_accum_buf until a 0x00 delimiter completes a COBS
// frame (COBS payloads never contain 0x00, so the first 0x00 is always the
// delimiter). Complete frames are moved into rx_frame_slot for the worker;
// frames completed while the worker is busy stay queued in rx_accum_buf and
// are drained by the worker before it exits.
static uint8_t rx_accum_buf[UART_RX_ACCUM_BUF_SIZE];
static volatile size_t rx_accum_len = 0;

static uint8_t rx_frame_slot[COBS_FRAME_BUF_SIZE];

// Pending-frame flag for the worker launch: != 0 means rx_frame_slot holds an
// unprocessed frame of that length (frame length excluding the 0x00
// delimiter). Written from IRQ context, read from the worker context.
volatile uint16_t full_frame_size = 0;

// Number of bytes of the current DMA RX transfer that earlier Rx events of
// the same transfer already appended to rx_accum_buf. Rx event sizes (half
// transfer, idle, transfer complete) are cumulative from the start of the
// DMA transfer, so every event re-reports uart_rx_dma_buf from offset 0 and
// only the range [rx_dma_consumed, size) carries new bytes.
static volatile uint16_t rx_dma_consumed = 0;

// Buffer for decoded payload
static uint8_t cobs_decoded_buf[COBS_DECODED_BUF_SIZE];
static size_t  cobs_decoded_len = 0;

UART_HandleTypeDef huart2;
DMA_HandleTypeDef hdma_usart2_rx;

// Move the next complete frame from the assembly buffer into the worker slot
// and return true, or return false if the buffer holds no complete frame. The
// frame length is stored in full_frame_size (0 for a stray empty frame, which
// leaves the slot free). Callers must block interrupts while calling this:
// the state is shared with HAL_UARTEx_RxEventCallback (IRQ context).
static bool uart_pop_frame_into_slot(void)
{
  size_t i = 0;

  while (i < rx_accum_len) {
    if (rx_accum_buf[i] != 0x00U) {
      i++;
      continue;
    }

    // 0x00 at index i terminates the frame occupying rx_accum_buf[0 .. i).
    if (i > COBS_FRAME_BUF_SIZE) {
      // Oversized frame: drop it including the delimiter, keep scanning.
      rx_accum_len -= i + 1;
      if (rx_accum_len > 0U) {
        memmove(rx_accum_buf, rx_accum_buf + i + 1, rx_accum_len);
      }
      i = 0;
      continue;
    }

    if (i > 0U) {
      memcpy(rx_frame_slot, rx_accum_buf, i);
    }
    full_frame_size = (uint16_t)i;

    // Drop frame and delimiter from the assembly buffer.
    rx_accum_len -= i + 1;
    if (rx_accum_len > 0U) {
      memmove(rx_accum_buf, rx_accum_buf + i + 1, rx_accum_len);
    }
    return true;
  }

  return false;
}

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

// Worker: process every pending frame, then finish via SVC.
void arot_uart_worker(uint8_t* data, uint16_t size)
{
  (void)data;
  (void)size;

#if defined(MEASURE_UART_SCREENING_CYCLES)
  isr_cycles_task_start = DWT->CYCCNT;
#endif

  for (;;) {
    uint16_t frame_len;
    uint32_t primask = __get_PRIMASK();

    // full_frame_size, rx_frame_slot and the assembly buffer are shared with
    // HAL_UARTEx_RxEventCallback (IRQ context): claim the next frame with
    // interrupts blocked.
    __disable_irq();
    if (full_frame_size == 0U) {
      // Nothing handed over: pull the next queued frame, if any.
      if (!uart_pop_frame_into_slot()) {
        __set_PRIMASK(primask);
        break;  // no complete frame anywhere: done
      }
    }
    frame_len = full_frame_size;
    __set_PRIMASK(primask);

    if (frame_len == 0U) {
      continue;  // stray empty frame: skip it
    }

    // process message in bootloader context (privileged, Thread mode).
    // The slot stays marked busy (full_frame_size != 0) while it is in use,
    // so the RX event callback keeps queuing frames instead of overwriting
    // the one being processed.
    on_uart_packet_received(rx_frame_slot, frame_len);

    full_frame_size = 0U;  // release the slot
  }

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

  // Reassemble frames: this event may carry any fragment of a frame, so
  // append all of its bytes and hand over each frame completed by a 0x00.
  // Event sizes are cumulative within one DMA transfer (a half-transfer event
  // followed by an idle event both count from offset 0), so skip the bytes
  // that an earlier event of this transfer already appended.
  for (uint16_t i = rx_dma_consumed; i < size; i++) {
    if (rx_accum_len >= sizeof(rx_accum_buf)) {
      // Assembly buffer full (worker stuck / retransmission storm): drop the
      // queued data and the rest of this batch; realign on the next 0x00.
      rx_accum_len = 0;
      break;
    }

    uint8_t byte = uart_rx_dma_buf[i];
    rx_accum_buf[rx_accum_len++] = byte;

    if (byte != 0x00U || full_frame_size != 0U) {
      continue;  // frame not complete yet, or worker busy: keep it queued
    }

    // Worker idle and a frame just completed: move it into the slot. The
    // pending-frame flag then makes USART2_IRQHandler launch the worker.
    (void)uart_pop_frame_into_slot();
  }

  // Clear stale RX error flags so they cannot abort later transfers, then
  // re-arm reception into the DMA buffer. A new transfer counts its bytes
  // from offset 0 again; if the re-arm is rejected the current transfer is
  // still running (half-transfer event) and the next event keeps counting
  // from this event's end.
  __HAL_UART_CLEAR_FLAG(&huart2, UART_CLEAR_OREF | UART_CLEAR_FEF | UART_CLEAR_NEF);
  if (HAL_UARTEx_ReceiveToIdle_DMA(&huart2, uart_rx_dma_buf, UART_RX_DMA_BUF_SIZE) == HAL_OK) {
    rx_dma_consumed = 0;
  } else {
    rx_dma_consumed = size;
  }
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