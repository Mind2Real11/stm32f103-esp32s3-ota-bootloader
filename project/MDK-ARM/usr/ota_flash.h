#pragma once

#include <stdint.h>
#include "../../../shared/ota_wire.h"

enum
{
	OtaFlashAppStartAddress = OtaWireAppBase,
	OtaFlashInfoStartAddress = OtaWireInfoBase,
	OtaFlashAppCapacity = OtaFlashInfoStartAddress - OtaFlashAppStartAddress
};

enum
{
	OtaFlashOk = 0,
	OtaFlashEraseOk = OtaFlashOk,
	OtaFlashUnlockFailed,
	OtaFlashEraseFailed,
	OtaFlashLockFailed,
	OtaFlashInvalidWriteBlock,
	OtaFlashWriteNeedsErase,
	OtaFlashProgramFailed,
	OtaFlashVerifyFailed,
	OtaFlashInvalidImage,
	OtaFlashCrcMismatch
};

typedef struct
{
	uint32_t u32ImageSize;
	uint32_t u32Offset;
	const uint8_t *pu8Data;
	uint32_t u32Length;
} OtaFlashWriteBlock;

typedef struct
{
	uint32_t u32ImageSize;
	uint32_t u32ImageCrc32;
} OtaFlashImage;

/* Bootloader 确认升级并保存 UPDATING 后调用。 */
/* NULL 忽略失败页。没有具体失败页时，输出 UINT32_MAX。 */
int iOtaFlashEraseApp(uint32_t *pu32FailedPageAddress);

/* 擦除 App 后调用。镜像大小和分包长度均为补齐前的字节数。 */
/* NULL 忽略失败地址。没有具体失败地址时，输出 UINT32_MAX。 */
int iOtaFlashWriteApp(const OtaFlashWriteBlock *pstWriteBlock, uint32_t *pu32FailedAddress);

/* 按镜像原始字节数读回 App Flash，使用 CRC-32/ISO-HDLC。 */
int iOtaFlashVerifyAppCrc32(const OtaFlashImage *pstImage);
