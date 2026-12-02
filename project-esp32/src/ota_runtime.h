#pragma once

#include "ota_cache.h"

struct OtaRuntimeStatus
{
	uint32_t u32ActiveSize;
	uint32_t u32ActiveCrc;
	uint32_t u32CandidateSize;
	uint32_t u32CandidateCrc;
	uint32_t u32Served;
	uint32_t u32TransferSize;
	bool bPending;
	bool bStaging;
	char acVersion[24];
	const char *pcPhase;
	int iError;
};

void vOtaRuntimeBegin(const uint8_t *pu8Seed, uint32_t u32SeedSize);
void vOtaRuntimePoll();
void vOtaRuntimeStatus(OtaRuntimeStatus *pstStatus);
int iOtaRuntimeReserve(const esp_partition_t **ppstPartition);
int iOtaRuntimePublish(const OtaCache *pstCache, const char *pcVersion);
void vOtaRuntimeStageFail(int iError);
int iOtaRuntimeStart(bool bAllowActive = false);
