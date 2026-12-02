#pragma once

#include <stdint.h>

struct OtaDownloadConfig
{
	char acManifestUrl[256];
	char acRootCa[4096];
};

bool bOtaParseCrc32(const char *pcText, uint32_t *pu32Crc);
bool bOtaDownloadBusy();
int iOtaDownloadStart(const OtaDownloadConfig *pstConfig);
void vOtaDownloadPoll();
