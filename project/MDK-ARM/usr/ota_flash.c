#include "ota_flash.h"
#include "ota_flash_internal.h"
#include "stm32f1xx_hal.h"
#include <stddef.h>

#if FLASH_PAGE_SIZE != 0x400U
#error "OTA Flash layout requires 1 KB pages"
#endif

int iOtaFlashProgramHalfword(uint32_t u32Address, uint16_t u16Halfword)
{
	const volatile uint16_t *pu16Destination = (const volatile uint16_t *)(uintptr_t)u32Address;
	const uint16_t u16Current = *pu16Destination;

	if (u16Current == u16Halfword)
	{
		return OtaFlashOk;
	}
	if (u16Current != UINT16_MAX)
	{
		return OtaFlashWriteNeedsErase;
	}
	if (HAL_FLASH_Program(FLASH_TYPEPROGRAM_HALFWORD, u32Address, u16Halfword) != HAL_OK)
	{
		return OtaFlashProgramFailed;
	}
	return *pu16Destination == u16Halfword ? OtaFlashOk : OtaFlashVerifyFailed;
}

static int iOtaFlashErasePages(
	uint32_t u32PageAddress, uint32_t u32PageCount, uint32_t *pu32FailedPageAddress)
{
	FLASH_EraseInitTypeDef stEraseConfig = {
		.TypeErase = FLASH_TYPEERASE_PAGES,
		.PageAddress = u32PageAddress,
		.NbPages = u32PageCount
	};
	uint32_t u32IgnoredPageAddress;

	if (pu32FailedPageAddress == NULL)
	{
		pu32FailedPageAddress = &u32IgnoredPageAddress;
	}
	*pu32FailedPageAddress = UINT32_MAX;

	if (HAL_FLASH_Unlock() != HAL_OK)
	{
		return OtaFlashUnlockFailed;
	}

	const HAL_StatusTypeDef halEraseStatus = HAL_FLASHEx_Erase(&stEraseConfig, pu32FailedPageAddress);
	const HAL_StatusTypeDef halLockStatus = HAL_FLASH_Lock();

	if (halEraseStatus != HAL_OK)
	{
		return OtaFlashEraseFailed;
	}
	return halLockStatus == HAL_OK ? OtaFlashEraseOk : OtaFlashLockFailed;
}

int iOtaFlashEraseApp(uint32_t *pu32FailedPageAddress)
{
	return iOtaFlashErasePages(
		OtaFlashAppStartAddress, OtaFlashAppCapacity / FLASH_PAGE_SIZE, pu32FailedPageAddress);
}

int iOtaFlashEraseInfoPage(void)
{
	return iOtaFlashErasePages(OtaFlashInfoStartAddress, 1U, NULL);
}

int iOtaFlashWriteApp(const OtaFlashWriteBlock *pstWriteBlock, uint32_t *pu32FailedAddress)
{
	if (pu32FailedAddress != NULL)
	{
		*pu32FailedAddress = UINT32_MAX;
	}
	if (pstWriteBlock == NULL || pstWriteBlock->pu8Data == NULL ||
		pstWriteBlock->u32Length == 0U ||
		!bOtaFlashImageSizeValid(pstWriteBlock->u32ImageSize) ||
		pstWriteBlock->u32Offset >= pstWriteBlock->u32ImageSize ||
		pstWriteBlock->u32Offset % sizeof(uint16_t) != 0U)
	{
		return OtaFlashInvalidWriteBlock;
	}

	const uint32_t u32Remaining = pstWriteBlock->u32ImageSize - pstWriteBlock->u32Offset;
	if (pstWriteBlock->u32Length > u32Remaining ||
		(pstWriteBlock->u32Length % sizeof(uint16_t) != 0U &&
		 pstWriteBlock->u32Length != u32Remaining))
	{
		return OtaFlashInvalidWriteBlock;
	}
	if (HAL_FLASH_Unlock() != HAL_OK)
	{
		return OtaFlashUnlockFailed;
	}

	int iStatus = OtaFlashOk;
	for (uint32_t u32Index = 0U; u32Index < pstWriteBlock->u32Length; u32Index += sizeof(uint16_t))
	{
		uint8_t u8HighByte = UINT8_MAX;
		if (u32Index + 1U < pstWriteBlock->u32Length)
		{
			u8HighByte = pstWriteBlock->pu8Data[u32Index + 1U];
		}
		const uint16_t u16Halfword =
			(uint16_t)(pstWriteBlock->pu8Data[u32Index] | ((uint16_t)u8HighByte << 8));
		const uint32_t u32Address = OtaFlashAppStartAddress + pstWriteBlock->u32Offset + u32Index;
		iStatus = iOtaFlashProgramHalfword(u32Address, u16Halfword);
		if (iStatus != OtaFlashOk)
		{
			if (pu32FailedAddress != NULL)
			{
				*pu32FailedAddress = u32Address;
			}
			break;
		}
	}

	const HAL_StatusTypeDef halLockStatus = HAL_FLASH_Lock();
	if (iStatus != OtaFlashOk)
	{
		return iStatus;
	}
	return halLockStatus == HAL_OK ? OtaFlashOk : OtaFlashLockFailed;
}

uint32_t u32OtaFlashCrc32(const volatile uint8_t *pu8Data, uint32_t u32Length)
{
	uint32_t u32Crc32 = UINT32_MAX;
	for (uint32_t u32Index = 0U; u32Index < u32Length; ++u32Index)
	{
		u32Crc32 ^= pu8Data[u32Index];
		for (uint8_t u8Bit = 0U; u8Bit < 8U; ++u8Bit)
		{
			const uint32_t u32LowBit = u32Crc32 & 1U;
			u32Crc32 >>= 1;
			if (u32LowBit != 0U)
			{
				u32Crc32 ^= 0xEDB88320U;
			}
		}
	}
	return u32Crc32 ^ UINT32_MAX;
}

int iOtaFlashVerifyAppCrc32(const OtaFlashImage *pstImage)
{
	if (pstImage == NULL || !bOtaFlashImageSizeValid(pstImage->u32ImageSize))
	{
		return OtaFlashInvalidImage;
	}

	const volatile uint8_t *pu8App = (const volatile uint8_t *)(uintptr_t)OtaFlashAppStartAddress;
	const uint32_t u32Crc32 = u32OtaFlashCrc32(pu8App, pstImage->u32ImageSize);
	return u32Crc32 == pstImage->u32ImageCrc32 ? OtaFlashOk : OtaFlashCrcMismatch;
}
