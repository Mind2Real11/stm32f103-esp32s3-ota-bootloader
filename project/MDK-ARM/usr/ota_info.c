#include "ota_info.h"
#include "ota_flash_internal.h"
#include "stm32f1xx_hal.h"
#include <stddef.h>

typedef struct
{
	uint16_t u16Magic;
	uint16_t u16State;
	OtaFlashImage stImage;
	uint32_t u32RecordCrc32;
	uint16_t u16Reserved;
	uint16_t u16Commit;
} OtaInfoRecord;

static const uint16_t u16OtaInfoMagic_ = 0x544FU;
static const uint16_t u16OtaInfoCommitted_ = 0U;
static const uint32_t u32OtaInfoLogEndAddress_ =
	OtaFlashInfoStartAddress + (FLASH_PAGE_SIZE / sizeof(OtaInfoRecord)) * sizeof(OtaInfoRecord);

static bool bOtaInfoRecordErased(const OtaInfoRecord *pstRecord)
{
	const uint8_t *pu8Record = (const uint8_t *)pstRecord;
	for (uint32_t u32Index = 0U; u32Index < sizeof(*pstRecord); ++u32Index)
	{
		if (pu8Record[u32Index] != UINT8_MAX)
		{
			return false;
		}
	}
	return true;
}

static bool bOtaInfoRecordValid(const OtaInfoRecord *pstRecord)
{
	if (pstRecord->u16Commit != u16OtaInfoCommitted_ || pstRecord->u16Magic != u16OtaInfoMagic_ ||
		pstRecord->u16State < OtaInfoNeedUpdate || pstRecord->u16State > OtaInfoAppValid ||
		!bOtaFlashImageSizeValid(pstRecord->stImage.u32ImageSize))
	{
		return false;
	}

	return u32OtaFlashCrc32((const uint8_t *)pstRecord, offsetof(OtaInfoRecord, u32RecordCrc32)) ==
		pstRecord->u32RecordCrc32;
}

static int iOtaInfoScan(OtaInfo *pstInfo, uint32_t *pu32NextAddress)
{
	int iStatus = OtaInfoNoRecord;
	*pu32NextAddress = OtaFlashInfoStartAddress;

	for (uint32_t u32Address = OtaFlashInfoStartAddress;
		 u32Address < u32OtaInfoLogEndAddress_; u32Address += sizeof(OtaInfoRecord))
	{
		const OtaInfoRecord stRecord = *(const volatile OtaInfoRecord *)(uintptr_t)u32Address;
		if (bOtaInfoRecordErased(&stRecord))
		{
			continue;
		}

		*pu32NextAddress = u32Address + sizeof(stRecord);
		if (bOtaInfoRecordValid(&stRecord))
		{
			pstInfo->u16State = stRecord.u16State;
			pstInfo->stImage = stRecord.stImage;
			iStatus = OtaFlashOk;
		}
	}
	return iStatus;
}

static int iOtaInfoAppend(uint32_t u32Address, uint16_t u16State, const OtaFlashImage *pstImage)
{
	OtaInfoRecord stRecord = {
		.u16Magic = u16OtaInfoMagic_,
		.u16State = u16State,
		.stImage = *pstImage,
		.u16Reserved = UINT16_MAX,
		.u16Commit = u16OtaInfoCommitted_
	};
	const uint8_t *pu8Record = (const uint8_t *)&stRecord;
	stRecord.u32RecordCrc32 = u32OtaFlashCrc32(pu8Record, offsetof(OtaInfoRecord, u32RecordCrc32));

	if (HAL_FLASH_Unlock() != HAL_OK)
	{
		return OtaFlashUnlockFailed;
	}

	int iStatus = OtaFlashOk;
	const uint32_t u32CommitOffset = offsetof(OtaInfoRecord, u16Commit);
	for (uint32_t u32Offset = 0U; u32Offset < u32CommitOffset; u32Offset += sizeof(uint16_t))
	{
		const uint16_t u16Halfword =
			(uint16_t)(pu8Record[u32Offset] | ((uint16_t)pu8Record[u32Offset + 1U] << 8));
		iStatus = iOtaFlashProgramHalfword(u32Address + u32Offset, u16Halfword);
		if (iStatus != OtaFlashOk)
		{
			break;
		}
	}

	if (iStatus == OtaFlashOk)
	{
		iStatus = iOtaFlashProgramHalfword(u32Address + u32CommitOffset, stRecord.u16Commit);
	}

	const HAL_StatusTypeDef halLockStatus = HAL_FLASH_Lock();
	if (iStatus != OtaFlashOk)
	{
		return iStatus;
	}
	return halLockStatus == HAL_OK ? OtaFlashOk : OtaFlashLockFailed;
}

int iOtaInfoRead(OtaInfo *pstInfo)
{
	if (pstInfo == NULL)
	{
		return OtaInfoInvalidArgument;
	}

	uint32_t u32NextAddress;
	return iOtaInfoScan(pstInfo, &u32NextAddress);
}

static int iOtaInfoSetPending(const OtaFlashImage *pstImage, uint16_t u16State, uint32_t u32RequiredRecords)
{
	if (pstImage == NULL || !bOtaFlashImageSizeValid(pstImage->u32ImageSize))
	{
		return OtaFlashInvalidImage;
	}

	OtaInfo stInfo;
	uint32_t u32NextAddress;
	const int iScanStatus = iOtaInfoScan(&stInfo, &u32NextAddress);
	const uint32_t u32FreeRecords = (u32OtaInfoLogEndAddress_ - u32NextAddress) / sizeof(OtaInfoRecord);

	if (u32FreeRecords >= u32RequiredRecords - 1U &&
		iScanStatus == OtaFlashOk && stInfo.u16State == u16State &&
		stInfo.stImage.u32ImageSize == pstImage->u32ImageSize &&
		stInfo.stImage.u32ImageCrc32 == pstImage->u32ImageCrc32)
	{
		return OtaFlashOk;
	}
	if (u32FreeRecords < u32RequiredRecords)
	{
		const int iEraseStatus = iOtaFlashEraseInfoPage();
		if (iEraseStatus != OtaFlashOk)
		{
			return iEraseStatus;
		}
		u32NextAddress = OtaFlashInfoStartAddress;
	}
	return iOtaInfoAppend(u32NextAddress, u16State, pstImage);
}

int iOtaInfoRequestUpdate(const OtaFlashImage *pstImage)
{
	return iOtaInfoSetPending(pstImage, OtaInfoNeedUpdate, 3U);
}

int iOtaInfoBeginUpdate(const OtaFlashImage *pstImage)
{
	return iOtaInfoSetPending(pstImage, OtaInfoUpdating, 2U);
}

int iOtaInfoCommitApp(void)
{
	OtaInfo stInfo;
	uint32_t u32NextAddress;
	if (iOtaInfoScan(&stInfo, &u32NextAddress) != OtaFlashOk || stInfo.u16State != OtaInfoUpdating)
	{
		return OtaInfoNotUpdating;
	}
	if (u32NextAddress == u32OtaInfoLogEndAddress_)
	{
		return OtaInfoFull;
	}

	const int iVerifyStatus = iOtaFlashVerifyAppCrc32(&stInfo.stImage);
	if (iVerifyStatus != OtaFlashOk)
	{
		return iVerifyStatus;
	}
	return iOtaInfoAppend(u32NextAddress, OtaInfoAppValid, &stInfo.stImage);
}
