#include "ota_cache.h"
#include "../../shared/ota_wire.h"

enum
{
	OtaCacheMagic = 0x3141544FU,
	OtaCacheCommit = 0,
	OtaCacheHeaderBodySize = 12,
	OtaCacheHeaderSize = 16,
	OtaCacheDataOffset = 0x1000
};

static int iOtaCacheVerify(const OtaCache *pstCache)
{
	uint8_t au8Block[256];
	uint32_t u32Crc = UINT32_MAX;
	uint32_t u32Offset = 0U;
	while (u32Offset < pstCache->u32ImageSize)
	{
		const uint32_t u32Remaining = pstCache->u32ImageSize - u32Offset;
		const uint32_t u32Length = u32Remaining < sizeof(au8Block) ? u32Remaining : sizeof(au8Block);
		const int iStatus = iOtaCacheRead(pstCache, u32Offset, au8Block, u32Length);
		if (iStatus != ESP_OK)
		{
			return iStatus;
		}
		u32Crc = u32OtaCrc32Accumulate(u32Crc, au8Block, u32Length);
		u32Offset += u32Length;
	}
	return (u32Crc ^ UINT32_MAX) == pstCache->u32ImageCrc32 ? ESP_OK : ESP_ERR_INVALID_CRC;
}

int iOtaCacheOpen(OtaCache *pstCache, uint8_t u8Slot)
{
	*pstCache = {};
	pstCache->pstPartition = esp_partition_find_first(
		ESP_PARTITION_TYPE_DATA, static_cast<esp_partition_subtype_t>(0x40),
		u8Slot == 0U ? "stm32_fw" : "stm32_fw_alt");
	if (pstCache->pstPartition == nullptr)
	{
		return ESP_ERR_NOT_FOUND;
	}
	if (pstCache->pstPartition->size < static_cast<uint32_t>(OtaCacheDataOffset) + OtaWireAppCapacity)
	{
		return ESP_ERR_INVALID_SIZE;
	}
	uint8_t au8Header[OtaCacheHeaderSize];
	const int iStatus = esp_partition_read(pstCache->pstPartition, 0U, au8Header, sizeof(au8Header));
	if (iStatus != ESP_OK)
	{
		return iStatus;
	}
	const uint32_t u32ImageSize = u32OtaWireGetWord(au8Header + 4);
	if (u32OtaWireGetWord(au8Header) != OtaCacheMagic ||
		u32OtaWireGetWord(au8Header + OtaCacheHeaderBodySize) != OtaCacheCommit ||
		!bOtaWireAppSizeValid(u32ImageSize))
	{
		return ESP_ERR_INVALID_STATE;
	}
	pstCache->u32ImageSize = u32ImageSize;
	pstCache->u32ImageCrc32 = u32OtaWireGetWord(au8Header + 8);
	return iOtaCacheVerify(pstCache);
}

int iOtaCacheSeed(OtaCache *pstCache, const uint8_t *pu8Image, uint32_t u32Size)
{
	if (pu8Image == nullptr || !bOtaWireAppSizeValid(u32Size) ||
		!bOtaWireAppVectorsValid(u32Size, u32OtaWireGetWord(pu8Image), u32OtaWireGetWord(pu8Image + 4)))
	{
		return ESP_ERR_INVALID_ARG;
	}
	OtaCacheWriter stWriter;
	int iStatus = iOtaCacheBegin(&stWriter, pstCache->pstPartition, u32Size, u32OtaCrc32(pu8Image, u32Size));
	if (iStatus == ESP_OK)
	{
		iStatus = iOtaCacheAppend(&stWriter, pu8Image, u32Size);
	}
	if (iStatus == ESP_OK)
	{
		iStatus = iOtaCacheFinish(&stWriter);
	}
	if (iStatus == ESP_OK)
	{
		*pstCache = stWriter.stCache;
	}
	return iStatus;
}

int iOtaCacheBegin(OtaCacheWriter *pstWriter, const esp_partition_t *pstPartition,
					  uint32_t u32Size, uint32_t u32Crc)
{
	*pstWriter = {};
	if (pstPartition == nullptr || !bOtaWireAppSizeValid(u32Size) ||
		pstPartition->size < OtaCacheDataOffset + u32Size)
	{
		return ESP_ERR_INVALID_ARG;
	}
	const int iStatus = esp_partition_erase_range(pstPartition, 0U, pstPartition->size);
	if (iStatus == ESP_OK)
	{
		pstWriter->stCache = {pstPartition, u32Size, u32Crc};
		pstWriter->u32Crc = UINT32_MAX;
	}
	return iStatus;
}

int iOtaCacheAppend(OtaCacheWriter *pstWriter, const uint8_t *pu8Data, uint32_t u32Length)
{
	if (pstWriter->stCache.pstPartition == nullptr ||
		u32Length > pstWriter->stCache.u32ImageSize - pstWriter->u32Written)
	{
		return ESP_ERR_INVALID_SIZE;
	}
	if (u32Length == 0U)
	{
		return ESP_OK;
	}
	const int iStatus = esp_partition_write(pstWriter->stCache.pstPartition,
		OtaCacheDataOffset + pstWriter->u32Written, pu8Data, u32Length);
	if (iStatus == ESP_OK)
	{
		pstWriter->u32Crc = u32OtaCrc32Accumulate(pstWriter->u32Crc, pu8Data, u32Length);
		pstWriter->u32Written += u32Length;
	}
	return iStatus;
}

int iOtaCacheFinish(const OtaCacheWriter *pstWriter)
{
	const OtaCache *pstCache = &pstWriter->stCache;
	if (pstCache->pstPartition == nullptr || pstWriter->u32Written != pstCache->u32ImageSize)
	{
		return ESP_ERR_INVALID_SIZE;
	}
	if ((pstWriter->u32Crc ^ UINT32_MAX) != pstCache->u32ImageCrc32)
	{
		return ESP_ERR_INVALID_CRC;
	}
	uint8_t au8Vectors[2U * sizeof(uint32_t)];
	int iStatus = iOtaCacheRead(pstCache, 0U, au8Vectors, sizeof(au8Vectors));
	if (iStatus == ESP_OK && !bOtaWireAppVectorsValid(pstCache->u32ImageSize,
		u32OtaWireGetWord(au8Vectors), u32OtaWireGetWord(au8Vectors + sizeof(uint32_t))))
	{
		return ESP_ERR_INVALID_ARG;
	}
	if (iStatus == ESP_OK)
	{
		iStatus = iOtaCacheVerify(pstCache);
	}
	if (iStatus != ESP_OK)
	{
		return iStatus;
	}

	uint8_t au8Header[OtaCacheHeaderSize];
	vOtaWirePutWord(au8Header, OtaCacheMagic);
	vOtaWirePutWord(au8Header + 4, pstCache->u32ImageSize);
	vOtaWirePutWord(au8Header + 8, pstCache->u32ImageCrc32);
	vOtaWirePutWord(au8Header + OtaCacheHeaderBodySize, OtaCacheCommit);
	iStatus = esp_partition_write(pstCache->pstPartition, 0U, au8Header, OtaCacheHeaderBodySize);
	if (iStatus != ESP_OK)
	{
		return iStatus;
	}
	return esp_partition_write(pstCache->pstPartition, OtaCacheHeaderBodySize,
							   au8Header + OtaCacheHeaderBodySize, OtaCacheHeaderSize - OtaCacheHeaderBodySize);
}

int iOtaCacheRead(const OtaCache *pstCache, uint32_t u32Offset, uint8_t *pu8Data, uint32_t u32Length)
{
	if (u32Offset > pstCache->u32ImageSize || u32Length > pstCache->u32ImageSize - u32Offset)
	{
		return ESP_ERR_INVALID_SIZE;
	}
	return esp_partition_read(pstCache->pstPartition, OtaCacheDataOffset + u32Offset, pu8Data, u32Length);
}
