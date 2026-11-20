/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
  ******************************************************************************
  * @attention
  *
  * <h2><center>&copy; Copyright (c) 2021 STMicroelectronics.
  * All rights reserved.</center></h2>
  *
  * This software component is licensed by ST under BSD 3-Clause license,
  * the "License"; You may not use this file except in compliance with the
  * License. You may obtain a copy of the License at:
  *                        opensource.org/licenses/BSD-3-Clause
  *
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"

#include "transition_handler.h"
#include "config/addresses/conf-addr.h"
#include "config/addresses/chip.h"
#include "stm32l4xx_nucleo.h"
#include "uart_handler.h"
#include "config/eval-config.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */

/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
LPTIM_HandleTypeDef hlptim1;

RNG_HandleTypeDef hrng;

TIM_HandleTypeDef htim2;



/* USER CODE BEGIN PV */

/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_TIM2_Init(void);
static void MX_RNG_Init(void);
static void MX_LPTIM1_Init(void);
/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */

void MPU_setup() {
  MPU_Region_InitTypeDef mpu_config = {0};
  HAL_MPU_Disable();

  for (int i=0; i<8; i++) {
    HAL_MPU_DisableRegion(i);
  }

  // Background region
  //mpu_config.Enable = MPU_REGION_ENABLE;
  //mpu_config.BaseAddress = 0;
  //mpu_config.Size = MPU_REGION_SIZE_4GB;
  //mpu_config.AccessPermission = MPU_REGION_FULL_ACCESS;
  //mpu_config.Number = MPU_REGION_NUMBER0;
  //mpu_config.IsCacheable = MPU_ACCESS_CACHEABLE;
  //mpu_config.IsBufferable = MPU_ACCESS_BUFFERABLE;
  //mpu_config.IsShareable = MPU_ACCESS_SHAREABLE;
  //mpu_config.DisableExec = MPU_INSTRUCTION_ACCESS_ENABLE;
  //mpu_config.TypeExtField = MPU_TEX_LEVEL0;
  //HAL_MPU_ConfigRegion(&mpu_config);

  // Unprivileged Code
  mpu_config.Enable = MPU_REGION_ENABLE;
  mpu_config.BaseAddress = APP_CODE_START;
  mpu_config.Size = MPU_REGION_SIZE_256KB;
  mpu_config.AccessPermission = MPU_REGION_FULL_ACCESS;
  mpu_config.Number = MPU_REGION_NUMBER0;
  mpu_config.IsCacheable = MPU_ACCESS_CACHEABLE;
  mpu_config.IsBufferable = MPU_ACCESS_NOT_BUFFERABLE;
  mpu_config.IsShareable = MPU_ACCESS_NOT_SHAREABLE;
  mpu_config.DisableExec = MPU_INSTRUCTION_ACCESS_ENABLE;
  mpu_config.TypeExtField = MPU_TEX_LEVEL0;
  HAL_MPU_ConfigRegion(&mpu_config);

  // Region 1: Unprivileged RAM
  mpu_config.BaseAddress = APP_RAM_START;
  mpu_config.Size = MPU_REGION_SIZE_128KB;
  mpu_config.AccessPermission = MPU_REGION_FULL_ACCESS;
  mpu_config.Number = MPU_REGION_NUMBER1;
  mpu_config.IsCacheable = MPU_ACCESS_CACHEABLE;
  mpu_config.IsBufferable = MPU_ACCESS_NOT_BUFFERABLE;
  mpu_config.IsShareable = MPU_ACCESS_SHAREABLE;
  mpu_config.DisableExec = MPU_INSTRUCTION_ACCESS_ENABLE; //enable execution to allow func
  HAL_MPU_ConfigRegion(&mpu_config);

  // Region 0: Privileged code
  /*mpu_config.Enable = MPU_REGION_ENABLE;
  mpu_config.BaseAddress = CHIP_FLASH_START;
  mpu_config.Size = MPU_REGION_SIZE_256KB;
  mpu_config.AccessPermission = MPU_REGION_PRIV_RW;
  mpu_config.IsCacheable = MPU_ACCESS_CACHEABLE;
  mpu_config.IsBufferable = MPU_ACCESS_NOT_BUFFERABLE;
  mpu_config.IsShareable = MPU_ACCESS_NOT_SHAREABLE;
  mpu_config.Number = MPU_REGION_NUMBER2;
  mpu_config.TypeExtField = MPU_TEX_LEVEL0;
  mpu_config.SubRegionDisable = 0x00;
  mpu_config.DisableExec = MPU_INSTRUCTION_ACCESS_ENABLE;
  HAL_MPU_ConfigRegion(&mpu_config);*/

  // Region 1: Privileged RAM
  /*mpu_config.BaseAddress = ACTIVE_ROT_RAM_SECURE_START;
  mpu_config.Size = MPU_REGION_SIZE_128KB;
  mpu_config.AccessPermission = MPU_REGION_PRIV_RW;
  mpu_config.Number = MPU_REGION_NUMBER3;
  mpu_config.IsCacheable = MPU_ACCESS_CACHEABLE;
  mpu_config.IsBufferable = MPU_ACCESS_NOT_BUFFERABLE;
  mpu_config.IsShareable = MPU_ACCESS_SHAREABLE;
  mpu_config.DisableExec = MPU_INSTRUCTION_ACCESS_ENABLE;
  HAL_MPU_ConfigRegion(&mpu_config);*/

  // Region 2: Shareable Memory, RW for privileged, RO for unprivileged
  mpu_config.BaseAddress = ACTIVE_ROT_RAM_CODE_START;
  mpu_config.Size = ARM_MPU_REGION_SIZE_4KB;
  mpu_config.AccessPermission = MPU_REGION_PRIV_RW_URO;
  mpu_config.IsCacheable = MPU_ACCESS_CACHEABLE;
  mpu_config.IsBufferable = MPU_ACCESS_NOT_BUFFERABLE;
  mpu_config.IsShareable = MPU_ACCESS_SHAREABLE;
  mpu_config.Number = MPU_REGION_NUMBER4;
  mpu_config.DisableExec = MPU_INSTRUCTION_ACCESS_ENABLE;
  HAL_MPU_ConfigRegion(&mpu_config);

  // Region 3: USART2
  mpu_config.BaseAddress = USART2_BASE;
  mpu_config.Size = ARM_MPU_REGION_SIZE_1KB;
  mpu_config.AccessPermission = MPU_REGION_PRIV_RW;
  mpu_config.IsShareable = MPU_ACCESS_SHAREABLE;
  mpu_config.IsBufferable = MPU_ACCESS_BUFFERABLE;
  mpu_config.IsCacheable = MPU_ACCESS_NOT_CACHEABLE;
  mpu_config.Number = MPU_REGION_NUMBER5;
  mpu_config.DisableExec = MPU_INSTRUCTION_ACCESS_DISABLE;
  HAL_MPU_ConfigRegion(&mpu_config);

  // Region 4: RCC
  //mpu_config.BaseAddress = RCC_BASE;
  //mpu_config.Size = ARM_MPU_REGION_SIZE_512B;
  //mpu_config.AccessPermission = MPU_REGION_PRIV_RW_URO;
  //mpu_config.IsShareable = MPU_ACCESS_NOT_SHAREABLE;
  //mpu_config.IsBufferable = MPU_ACCESS_BUFFERABLE;



  //printf("Enabling MPU!\n");

  HAL_MPU_Enable(MPU_HFNMI_PRIVDEF); //MPU_HFNMI_PRIVDEF
}




/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{

  /* USER CODE BEGIN 1 */
#if defined(APP_BASELINE_WITHOUT_AROT)
  __asm__ __volatile__("MOV R5, %0\n\t" //Load jump address into R5
                           // Jump to application binary
                           "LDR R4, [R5, #4]\n\t" // Extract address of first instruction to execute from jump address
                           "BX R4\n\t" //Execute jump to first instruction
              :
              : "r" (APP_CODE_START)
              : "r4", "r5"
              );
#endif
  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_DMA_Init();
  //MX_TIM2_Init();
  MX_USART2_UART_Init();
  //MX_RNG_Init();
  //MX_LPTIM1_Init();
  /* USER CODE BEGIN 2 */
  SCB->VTOR = ACTIVE_ROT_CODE_START;
  //HAL_InitTick(TICK_INT_PRIORITY);
  uart_transmit_cobs_string("ARoT setup.\n");
  MPU_setup();
  SCB->SHCSR |= SCB_SHCSR_MEMFAULTENA_Msk;
  BSP_LED_Init(LED2);

  // Start the counter in interrupt mode; Period is ARR value
  //HAL_LPTIM_Counter_Start_IT(&hlptim1, 327679);
  BSP_PB_Init(BUTTON_USER, BUTTON_MODE_EXTI);

  uart_transmit_cobs_string("ARoT booted! Launching App now. \n");

#if defined(MEASURE_INTERRUPT_DELEGATION_CYCLES) || defined(MEASURE_SERVICE_CALL_CYCLES) || defined(MEASURE_UART_SCREENING_CYCLES) || defined(MEASURE_TICK_CYCLES)
  // Init Cycle Counter
  CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;  // enable trace
  DWT->CYCCNT = 0;
  DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;             // start cycle counter
#endif

  boot_app();

  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
    while (1) {
    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
    }
  /* USER CODE END 3 */
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Configure the main internal regulator output voltage
  */
  if (HAL_PWREx_ControlVoltageScaling(PWR_REGULATOR_VOLTAGE_SCALE1) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_LSI|RCC_OSCILLATORTYPE_MSI;
  RCC_OscInitStruct.LSIState = RCC_LSI_ON;
  RCC_OscInitStruct.MSIState = RCC_MSI_ON;
  RCC_OscInitStruct.MSICalibrationValue = 0;
  RCC_OscInitStruct.MSIClockRange = RCC_MSIRANGE_6;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_MSI;
  RCC_OscInitStruct.PLL.PLLM = 1;
  RCC_OscInitStruct.PLL.PLLN = 40;
  RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV7;
  RCC_OscInitStruct.PLL.PLLQ = RCC_PLLQ_DIV2;
  RCC_OscInitStruct.PLL.PLLR = RCC_PLLR_DIV2;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV1;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_4) != HAL_OK)
  {
    Error_Handler();
  }
}

/**
  * @brief GPIO Initialization Function
  * @param None
  * @retval None
  */
static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  /* USER CODE BEGIN MX_GPIO_Init_1 */
  /* USER CODE END MX_GPIO_Init_1 */

  /* GPIO Ports Clock Enable */
  __HAL_RCC_GPIOA_CLK_ENABLE();

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(Output_GPIO_Port, Output_Pin, GPIO_PIN_RESET);

  /*Configure GPIO pin : Output_Pin */
  GPIO_InitStruct.Pin = Output_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_HIGH;
  HAL_GPIO_Init(Output_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pins : PA9 PA10 */
  GPIO_InitStruct.Pin = GPIO_PIN_9|GPIO_PIN_10;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  GPIO_InitStruct.Alternate = GPIO_AF7_USART1;
  HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

  /* USER CODE BEGIN MX_GPIO_Init_2 */
  /* USER CODE END MX_GPIO_Init_2 */
}

/* USER CODE BEGIN 4 */
/* USER CODE END 4 */

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
    /* User can add his own implementation to report the HAL error return state */
    __disable_irq();
    while (1) {
    }
  /* USER CODE END Error_Handler_Debug */
}
#ifdef USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
