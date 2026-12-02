#include "ota_update.h"
#include "ota_info.h"
#include "ota_uart.h"
#include "stm32f1xx_hal.h"
#include <stddef.h>

static OtaFlashImage stOtaImageDecode(const uint8_t *pu8Payload)
{
	const OtaFlashImage stImage = {
		.u32ImageSize = u32OtaWireGetWord(pu8Payload),
		.u32ImageCrc32 = u32OtaWireGetWord(pu8Payload + OtaWireOffsetSize)
	};
	return stImage;
}

static void vOtaSendImage(uint8_t u8Type, const OtaFlashImage *pstImage)
{
	uint8_t au8Payload[OtaWireImageSize];
	vOtaWirePutWord(au8Payload, pstImage->u32ImageSize);
	vOtaWirePutWord(au8Payload + OtaWireOffsetSize, pstImage->u32ImageCrc32);
	const OtaWireFrame stFrame = {u8Type, sizeof(au8Payload), au8Payload};
	(void)bOtaUartSend(&stFrame);
}

static void vOtaSendFailure(int iStatus)
{
	uint8_t au8Payload[OtaWireOffsetSize];
	vOtaWirePutWord(au8Payload, (uint32_t)iStatus);
	const OtaWireFrame stFrame = {OtaWireFailure, sizeof(au8Payload), au8Payload};
	(void)bOtaUartSend(&stFrame);
}

#ifdef BOOTLOADER_BUILD
enum
{
	OtaBootWaitManifest = 0,
	OtaBootWaitFirstBlock,
	OtaBootReceiveBlocks,
	OtaBootFailed
};

static uint8_t u8BootState_;
static bool bRequestSent_;
static uint32_t u32LastRequest_;
static uint32_t u32NextOffset_;
static OtaFlashImage stPendingImage_;

static void vOtaBootManifest(const OtaWireFrame *pstFrame)
{
	if (pstFrame->u16Length != OtaWireImageSize)
	{
		return;
	}
	const OtaFlashImage stImage = stOtaImageDecode(pstFrame->pu8Payload);
	if (!bOtaWireAppSizeValid(stImage.u32ImageSize))
	{
		return;
	}
	OtaInfo stInfo;
	if (iOtaInfoRead(&stInfo) == OtaFlashOk && stInfo.u16State != OtaInfoAppValid &&
		(stInfo.stImage.u32ImageSize != stImage.u32ImageSize ||
		 stInfo.stImage.u32ImageCrc32 != stImage.u32ImageCrc32))
	{
		return;
	}
	stPendingImage_ = stImage;
	u32NextOffset_ = 0U;
	bRequestSent_ = false;
	u8BootState_ = OtaBootWaitFirstBlock;
}

static void vOtaBootFail(int iStatus)
{
	u8BootState_ = OtaBootFailed;
	vOtaSendFailure(iStatus);
}

static void vOtaBootBlock(const OtaWireFrame *pstFrame)
{
	const uint32_t u32Remaining = stPendingImage_.u32ImageSize - u32NextOffset_;
	const uint32_t u32Size = u32Remaining < OtaWireBlockSize ? u32Remaining : OtaWireBlockSize;
	if (pstFrame->u16Length != OtaWireOffsetSize + u32Size ||
		u32OtaWireGetWord(pstFrame->pu8Payload) != u32NextOffset_)
	{
		return;
	}

	const uint8_t *pu8Data = pstFrame->pu8Payload + OtaWireOffsetSize;
	if (u8BootState_ == OtaBootWaitFirstBlock)
	{
		if (!bOtaWireAppVectorsValid(stPendingImage_.u32ImageSize, u32OtaWireGetWord(pu8Data),
									u32OtaWireGetWord(pu8Data + OtaWireOffsetSize)))
		{
			vOtaBootFail(OtaFlashInvalidImage);
			return;
		}
		int iStatus = iOtaInfoBeginUpdate(&stPendingImage_);
		if (iStatus == OtaFlashOk)
		{
			iStatus = iOtaFlashEraseApp(NULL);
		}
		if (iStatus != OtaFlashOk)
		{
			vOtaBootFail(iStatus);
			return;
		}
		u8BootState_ = OtaBootReceiveBlocks;
	}

	const OtaFlashWriteBlock stBlock = {stPendingImage_.u32ImageSize, u32NextOffset_, pu8Data, u32Size};
	int iStatus = iOtaFlashWriteApp(&stBlock, NULL);
	if (iStatus != OtaFlashOk)
	{
		vOtaBootFail(iStatus);
		return;
	}
	u32NextOffset_ += u32Size;
	if (u32NextOffset_ == stPendingImage_.u32ImageSize)
	{
		iStatus = iOtaInfoCommitApp();
		if (iStatus != OtaFlashOk)
		{
			vOtaBootFail(iStatus);
			return;
		}
		vOtaSendImage(OtaWireDone, &stPendingImage_);
		NVIC_SystemReset();
	}
	bRequestSent_ = false;
}

void vOtaUpdatePoll(void)
{
	OtaWireFrame stFrame;
	if (bOtaUartReceive(&stFrame))
	{
		if (u8BootState_ == OtaBootWaitManifest && stFrame.u8Type == OtaWireManifest)
		{
			vOtaBootManifest(&stFrame);
		}
		else if ((u8BootState_ == OtaBootWaitFirstBlock || u8BootState_ == OtaBootReceiveBlocks) &&
				 stFrame.u8Type == OtaWireData)
		{
			vOtaBootBlock(&stFrame);
		}
	}

	const uint32_t u32Now = HAL_GetTick();
	if (u8BootState_ == OtaBootFailed || (bRequestSent_ && u32Now - u32LastRequest_ < 600U))
	{
		return;
	}
	uint8_t au8Offset[OtaWireOffsetSize];
	vOtaWirePutWord(au8Offset, u32NextOffset_);
	const bool bWantManifest = u8BootState_ == OtaBootWaitManifest;
	const OtaWireFrame stRequest = {
		bWantManifest ? OtaWireHello : OtaWireRead,
		bWantManifest ? 0U : sizeof(au8Offset),
		au8Offset
	};
	(void)bOtaUartSend(&stRequest);
	bRequestSent_ = true;
	u32LastRequest_ = u32Now;
}
#else
void vOtaUpdatePoll(void)
{
	OtaWireFrame stFrame;
	if (!bOtaUartReceive(&stFrame))
	{
		return;
	}
	if (stFrame.u8Type == OtaWireStatusQuery && stFrame.u16Length == 0U)
	{
		OtaInfo stInfo;
		if (iOtaInfoRead(&stInfo) == OtaFlashOk && stInfo.u16State == OtaInfoAppValid)
		{
			vOtaSendImage(OtaWireStatus, &stInfo.stImage);
		}
		return;
	}
	if (stFrame.u8Type != OtaWireNotify || stFrame.u16Length != OtaWireImageSize)
	{
		return;
	}
	const OtaFlashImage stImage = stOtaImageDecode(stFrame.pu8Payload);
	const int iStatus = bOtaWireAppSizeValid(stImage.u32ImageSize) ?
		iOtaInfoRequestUpdate(&stImage) : OtaFlashInvalidImage;
	if (iStatus != OtaFlashOk)
	{
		vOtaSendFailure(iStatus);
		return;
	}
	vOtaSendImage(OtaWireAccepted, &stImage);
	NVIC_SystemReset();
}
#endif
