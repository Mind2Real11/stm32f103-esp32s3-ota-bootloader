#include "boot_jump.h"
#include "boot_decision.h"
#include "ota_flash.h"
#include "stm32f1xx_hal.h"

__NO_RETURN void vBootStartApp(uint32_t u32AppMsp, uint32_t u32ResetHandler);

int iBootJumpToApp(void)
{
	if (__get_IPSR() != 0U || (__get_CONTROL() & CONTROL_nPRIV_Msk) != 0U ||
		__get_PRIMASK() != 0U || __get_BASEPRI() != 0U || __get_FAULTMASK() != 0U)
	{
		return BootJumpInvalidContext;
	}
	if (iBootDecide() != BootDecisionEnterApp)
	{
		return BootJumpAppInvalid;
	}

	/* RCC 复位过程使用 HAL 的 SysTick 超时。 */
	const uint32_t u32SysTickMask = SysTick_CTRL_ENABLE_Msk | SysTick_CTRL_TICKINT_Msk;
	if ((SysTick->CTRL & u32SysTickMask) != u32SysTickMask)
	{
		return BootJumpInvalidContext;
	}
	if (HAL_RCC_DeInit() != HAL_OK)
	{
		return BootJumpClockResetFailed;
	}

	const volatile uint32_t *pu32Vectors = (const volatile uint32_t *)(uintptr_t)OtaFlashAppStartAddress;
	const uint32_t u32AppMsp = pu32Vectors[0];
	const uint32_t u32ResetHandler = pu32Vectors[1];

	__disable_irq();
	(void)HAL_DeInit();
	SysTick->CTRL = 0U;
	SysTick->LOAD = 0U;
	SysTick->VAL = 0U;

	const uint32_t u32IrqBankCount =
		((SCnSCB->ICTR & SCnSCB_ICTR_INTLINESNUM_Msk) >> SCnSCB_ICTR_INTLINESNUM_Pos) + 1U;
	for (uint32_t u32Bank = 0U; u32Bank < u32IrqBankCount; ++u32Bank)
	{
		NVIC->ICER[u32Bank] = UINT32_MAX;
		NVIC->ICPR[u32Bank] = UINT32_MAX;
	}

	SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk | SCB_ICSR_PENDSVCLR_Msk;
	SCB->VTOR = OtaFlashAppStartAddress;
	__DSB();
	__ISB();
	vBootStartApp(u32AppMsp, u32ResetHandler);
}
