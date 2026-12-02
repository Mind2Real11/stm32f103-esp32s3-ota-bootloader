#pragma once

#include <esp_partition.h>

struct OtaCache
{
	const esp_partition_t *pstPartition;
	uint32_t u32ImageSize;
	uint32_t u32ImageCrc32;
};

struct OtaCacheWriter
{
	OtaCache stCache;
	uint32_t u32Written;
	uint32_t u32Crc;
};

int iOtaCacheOpen(OtaCache *pstCache, uint8_t u8Slot = 0U);
int iOtaCacheSeed(OtaCache *pstCache, const uint8_t *pu8Image, uint32_t u32Size);
int iOtaCacheRead(const OtaCache *pstCache, uint32_t u32Offset, uint8_t *pu8Data, uint32_t u32Length);
int iOtaCacheBegin(OtaCacheWriter *pstWriter, const esp_partition_t *pstPartition,
					  uint32_t u32Size, uint32_t u32Crc);
int iOtaCacheAppend(OtaCacheWriter *pstWriter, const uint8_t *pu8Data, uint32_t u32Length);
int iOtaCacheFinish(const OtaCacheWriter *pstWriter);
