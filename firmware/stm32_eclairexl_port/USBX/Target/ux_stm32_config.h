/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file    ux_stm32_config.h
  * @author  MCD Application Team
  * @brief   USBX STM32 config header file
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2021 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */
/* Define to prevent recursive inclusion -------------------------------------*/
#ifndef __UX_STM32_CONFIG_H__
#define __UX_STM32_CONFIG_H__

#ifdef __cplusplus
extern "C" {
#endif

/* Includes ------------------------------------------------------------------*/
#include "stm32f4xx_hal.h"

/* USER CODE BEGIN Private Includes */

/* USER CODE BEGIN Private Includes */

/* Private defines -----------------------------------------------------------*/

#define UX_DCD_STM32_MAX_ED                                     6

/* Tonnere: HAL F4 1.8.5 implements HAL_HCD_HC_SetHubInfo/ClearHubInfo and the
   ULPI SSPLIT/CSPLIT machinery, so let the ST USBX host glue drive split
   transactions for LS/FS devices behind a HS hub on OTG_HS. */
#define USBH_HAL_HUB_SPLIT_SUPPORTED

/* USER CODE BEGIN Private defines */

/* USER CODE END Private defines */

/* USER CODE BEGIN 1 */

/* USER CODE END 1 */

#ifdef __cplusplus
}
#endif
#endif  /* __UX_STM32_CONFIG_H__ */
