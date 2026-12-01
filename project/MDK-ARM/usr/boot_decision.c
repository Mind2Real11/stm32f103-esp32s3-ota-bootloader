#include "boot_decision.h"
#include "ota_info.h"
#include <stdbool.h>

static bool bBootAppVectorsValid(uint32_t u32ImageSize)
{
	const uint32_t u32VectorHeaderSize = 2U * sizeof(uint32_t);
	if (u32ImageSize < u32VectorHeaderSize + sizeof(uint16_t) ||
		u32ImageSize > OtaFlashAppCapacity)
	{
		return false;
	}

	const volatile uint32_t *pu32Vectors = (const volatile uint32_t *)(uintptr_t)OtaFlashAppStartAddress;
	const uint32_t u32AppMsp = pu32Vectors[0];
	if (u32AppMsp <= 0x20000000U || u32AppMsp > 0x20005000U || u32AppMsp % 8U != 0U)
	{
		return false;
	}

	const uint32_t u32ThumbBit = 1U;
	const uint32_t u32ResetHandler = pu32Vectors[1];
	const uint32_t u32ResetAddress = u32ResetHandler & ~u32ThumbBit;
	return (u32ResetHandler & u32ThumbBit) != 0U &&
		u32ResetAddress >= OtaFlashAppStartAddress + u32VectorHeaderSize &&
		u32ResetAddress <= OtaFlashAppStartAddress + u32ImageSize - sizeof(uint16_t);
}

int iBootDecide(void)
{
	OtaInfo stInfo;
	if (iOtaInfoRead(&stInfo) != OtaFlashOk || stInfo.u16State != OtaInfoAppValid ||
		!bBootAppVectorsValid(stInfo.stImage.u32ImageSize) ||
		iOtaFlashVerifyAppCrc32(&stInfo.stImage) != OtaFlashOk)
	{
		return BootDecisionStay;
	}
	return BootDecisionEnterApp;
}
