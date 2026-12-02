#include "main.h"
#include "gpio.h"
#include "stm32f1xx_hal.h"
#include "ota_update.h"
#include "usart.h"

#ifdef BOOTLOADER_BUILD
#include "boot_jump.h"
#endif

void SystemClock_Config(void);

int main(void)
{
	HAL_Init();
#ifdef BOOTLOADER_BUILD
	/* 跳转失败时继续初始化 Bootloader。 */
	const int iJumpStatus = iBootJumpToApp();
#endif
	SystemClock_Config();
	MX_GPIO_Init();
	MX_USART1_UART_Init();
	
	uint32_t u32LedTick = HAL_GetTick();
	HAL_GPIO_TogglePin(GPIOC, GPIO_PIN_13);
	while (1)
	{
#ifdef BOOTLOADER_BUILD
		if (iJumpStatus == BootJumpAppInvalid)
#endif
		{
			vOtaUpdatePoll();
		}
		const uint32_t u32Now = HAL_GetTick();
		if (u32Now - u32LedTick >= 100U)
		{
			u32LedTick = u32Now;
			HAL_GPIO_TogglePin(GPIOC, GPIO_PIN_13);
		}
	}
}
