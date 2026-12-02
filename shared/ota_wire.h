#pragma once

#include <stdbool.h>
#include <stdint.h>

enum
{
	OtaWireAppBase = 0x08004000U,
	OtaWireInfoBase = 0x0800FC00U,
	OtaWireAppCapacity = OtaWireInfoBase - OtaWireAppBase,
	OtaWireBaudRate = 115200,
	OtaWireImageSize = 8,
	OtaWireOffsetSize = 4,
	OtaWireBlockSize = 128,
	OtaWireMaxPayload = OtaWireOffsetSize + OtaWireBlockSize,
	OtaWireHeaderSize = 5,
	OtaWireCrcSize = 4,
	OtaWireMaxFrame = OtaWireHeaderSize + OtaWireMaxPayload + OtaWireCrcSize,
	OtaWireSyncFirst = 0xA5,
	OtaWireSyncSecond = 0x5A
};

enum
{
	OtaWireNotify = 1,
	OtaWireAccepted,
	OtaWireHello,
	OtaWireManifest,
	OtaWireRead,
	OtaWireData,
	OtaWireDone,
	OtaWireFailure,
	OtaWireStatusQuery,
	OtaWireStatus
};

typedef struct
{
	uint8_t u8Type;
	uint16_t u16Length;
	const uint8_t *pu8Payload;
} OtaWireFrame;

typedef struct
{
	uint8_t au8Bytes[OtaWireMaxFrame];
	uint16_t u16Used;
	uint32_t u32LastByteTick;
} OtaWireParser;

static inline uint32_t u32OtaCrc32Accumulate(
	uint32_t u32Crc, const volatile uint8_t *pu8Data, uint32_t u32Length)
{
	for (uint32_t u32Index = 0U; u32Index < u32Length; ++u32Index)
	{
		u32Crc ^= pu8Data[u32Index];
		for (uint8_t u8Bit = 0U; u8Bit < 8U; ++u8Bit)
		{
			const uint32_t u32LowBit = u32Crc & 1U;
			u32Crc >>= 1;
			if (u32LowBit != 0U)
			{
				u32Crc ^= 0xEDB88320U;
			}
		}
	}
	return u32Crc;
}

static inline uint32_t u32OtaCrc32(const volatile uint8_t *pu8Data, uint32_t u32Length)
{
	return u32OtaCrc32Accumulate(UINT32_MAX, pu8Data, u32Length) ^ UINT32_MAX;
}

static inline uint32_t u32OtaWireGetWord(const uint8_t *pu8Data)
{
	uint32_t u32Value = 0U;
	for (uint8_t u8Index = 0U; u8Index < sizeof(u32Value); ++u8Index)
	{
		u32Value |= (uint32_t)pu8Data[u8Index] << (8U * u8Index);
	}
	return u32Value;
}

static inline void vOtaWirePutWord(uint8_t *pu8Data, uint32_t u32Value)
{
	for (uint8_t u8Index = 0U; u8Index < sizeof(u32Value); ++u8Index)
	{
		pu8Data[u8Index] = (uint8_t)(u32Value >> (8U * u8Index));
	}
}

static inline bool bOtaWireAppSizeValid(uint32_t u32Size)
{
	return u32Size >= 10U && u32Size <= OtaWireAppCapacity;
}

static inline bool bOtaWireAppVectorsValid(uint32_t u32Size, uint32_t u32Msp, uint32_t u32Reset)
{
	const uint32_t u32ThumbBit = 1U;
	const uint32_t u32ResetAddress = u32Reset & ~u32ThumbBit;
	return bOtaWireAppSizeValid(u32Size) &&
		u32Msp > 0x20000000U && u32Msp <= 0x20005000U && u32Msp % 8U == 0U &&
		(u32Reset & u32ThumbBit) != 0U &&
		u32ResetAddress >= OtaWireAppBase + 2U * sizeof(uint32_t) &&
		u32ResetAddress <= OtaWireAppBase + u32Size - sizeof(uint16_t);
}

static inline uint16_t u16OtaWireEncode(uint8_t *pu8Bytes, const OtaWireFrame *pstFrame)
{
	if (pstFrame->u16Length > OtaWireMaxPayload)
	{
		return 0U;
	}
	pu8Bytes[0] = OtaWireSyncFirst;
	pu8Bytes[1] = OtaWireSyncSecond;
	pu8Bytes[2] = pstFrame->u8Type;
	pu8Bytes[3] = (uint8_t)pstFrame->u16Length;
	pu8Bytes[4] = (uint8_t)(pstFrame->u16Length >> 8);
	for (uint16_t u16Index = 0U; u16Index < pstFrame->u16Length; ++u16Index)
	{
		pu8Bytes[OtaWireHeaderSize + u16Index] = pstFrame->pu8Payload[u16Index];
	}
	const uint16_t u16BodyEnd = OtaWireHeaderSize + pstFrame->u16Length;
	vOtaWirePutWord(pu8Bytes + u16BodyEnd, u32OtaCrc32(pu8Bytes + 2, u16BodyEnd - 2U));
	return u16BodyEnd + OtaWireCrcSize;
}

static inline bool bOtaWireReceiveByte(
	OtaWireParser *pstParser, uint8_t u8Byte, uint32_t u32Now, OtaWireFrame *pstFrame)
{
	if (u32Now - pstParser->u32LastByteTick >= 80U)
	{
		pstParser->u16Used = 0U;
	}
	pstParser->u32LastByteTick = u32Now;
	if (pstParser->u16Used < 2U)
	{
		if (pstParser->u16Used == 1U && u8Byte == OtaWireSyncSecond)
		{
			pstParser->au8Bytes[1] = u8Byte;
			pstParser->u16Used = 2U;
		}
		else
		{
			pstParser->u16Used = u8Byte == OtaWireSyncFirst ? 1U : 0U;
			pstParser->au8Bytes[0] = u8Byte;
		}
		return false;
	}

	pstParser->au8Bytes[pstParser->u16Used++] = u8Byte;
	if (pstParser->u16Used < OtaWireHeaderSize)
	{
		return false;
	}
	const uint8_t *pu8Bytes = pstParser->au8Bytes;
	const uint16_t u16Length = pu8Bytes[3] | ((uint16_t)pu8Bytes[4] << 8);
	if (u16Length > OtaWireMaxPayload)
	{
		pstParser->u16Used = 0U;
		return false;
	}
	const uint16_t u16BodyEnd = OtaWireHeaderSize + u16Length;
	if (pstParser->u16Used < u16BodyEnd + OtaWireCrcSize)
	{
		return false;
	}
	pstParser->u16Used = 0U;
	if (u32OtaCrc32(pu8Bytes + 2, u16BodyEnd - 2U) != u32OtaWireGetWord(pu8Bytes + u16BodyEnd))
	{
		return false;
	}
	pstFrame->u8Type = pu8Bytes[2];
	pstFrame->u16Length = u16Length;
	pstFrame->pu8Payload = pu8Bytes + OtaWireHeaderSize;
	return true;
}
