#include "boot_decision.h"
#include "ota_info.h"
#include <stdbool.h>

static bool bBootAppVectorsValid(uint32_t u32ImageSize)
{
	const volatile uint32_t *pu32Vectors = (const volatile uint32_t *)(uintptr_t)OtaFlashAppStartAddress;
	return bOtaWireAppVectorsValid(u32ImageSize, pu32Vectors[0], pu32Vectors[1]);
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
