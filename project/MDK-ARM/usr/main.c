#include "main.h"
#include "gpio.h"
#include "stm32f1xx_hal.h"

#ifdef BOOTLOADER_BUILD
#include "boot_jump.h"
#endif

void SystemClock_Config(void);

int main(void)
{
	HAL_Init();
#ifdef BOOTLOADER_BUILD
	/* 跳转失败时继续初始化 Bootloader。 */
	(void)iBootJumpToApp();
#endif
	SystemClock_Config();
	MX_GPIO_Init();
	while (1)
	{
		HAL_GPIO_TogglePin(GPIOC, GPIO_PIN_13);
		HAL_Delay(500);
	}
}
