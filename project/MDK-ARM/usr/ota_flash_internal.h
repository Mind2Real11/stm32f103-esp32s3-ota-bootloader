#pragma once

#include <stdbool.h>
#include <stdint.h>

enum
{
	OtaFlashAppStartAddress = 0x08004000U,
	OtaFlashInfoStartAddress = 0x0800FC00U,
	OtaFlashAppCapacity = OtaFlashInfoStartAddress - OtaFlashAppStartAddress
};

static inline bool bOtaFlashImageSizeValid(uint32_t u32ImageSize)
{
	return u32ImageSize != 0U && u32ImageSize <= OtaFlashAppCapacity;
}

uint32_t u32OtaFlashCrc32(const volatile uint8_t *pu8Data, uint32_t u32Length);

/* 调用者负责解锁和上锁。 */
int iOtaFlashProgramHalfword(uint32_t u32Address, uint16_t u16Halfword);

int iOtaFlashEraseInfoPage(void);
