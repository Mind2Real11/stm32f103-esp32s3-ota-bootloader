#include <Arduino.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <WiFi.h>
#include <cJSON.h>
#include <ctype.h>
#include <time.h>
#include "ota_download.h"
#include "ota_runtime.h"
#include "../../shared/ota_wire.h"

struct OtaManifest
{
	char acVersion[24];
	char acFile[96];
	uint32_t u32Size;
	uint32_t u32Crc;
};

struct OtaDownloadJob
{
	OtaDownloadConfig stConfig;
	const esp_partition_t *pstPartition;
};

struct OtaDownloadResult
{
	OtaCache stCache;
	OtaManifest stManifest;
	int iStatus;
};

static OtaDownloadJob stJob_;
static QueueHandle_t pstResults_;
static bool bBusy_;

bool bOtaParseCrc32(const char *pcText, uint32_t *pu32Crc)
{
	if (strlen(pcText) != 8U)
	{
		return false;
	}
	uint32_t u32Value = 0U;
	for (const char *pcDigit = pcText; *pcDigit != '\0'; ++pcDigit)
	{
		const char cDigit = *pcDigit;
		if (!isxdigit(static_cast<unsigned char>(cDigit)))
		{
			return false;
		}
		const uint32_t u32Hex = (cDigit >= '0' && cDigit <= '9') ?
			cDigit - '0' : tolower(static_cast<unsigned char>(cDigit)) - 'a' + 10;
		u32Value = (u32Value << 4) | u32Hex;
	}
	*pu32Crc = u32Value;
	return true;
}

class OtaDownloadSink : public Stream
{
public:
	OtaDownloadSink(uint8_t *pu8Buffer, size_t uCapacity)
		: pu8Buffer_(pu8Buffer), uCapacity_(uCapacity), pstWriter_(nullptr) {}

	explicit OtaDownloadSink(OtaCacheWriter *pstWriter)
		: pu8Buffer_(nullptr), uCapacity_(pstWriter->stCache.u32ImageSize), pstWriter_(pstWriter) {}

	size_t write(uint8_t u8Byte) override { return write(&u8Byte, 1U); }
	size_t write(const uint8_t *pu8Data, size_t uLength) override
	{
		if (iStatus != ESP_OK)
		{
			return 0U;
		}
		if (uLength > uCapacity_ - uWritten)
		{
			iStatus = ESP_ERR_INVALID_SIZE;
			return 0U;
		}
		if (pstWriter_ == nullptr)
		{
			memcpy(pu8Buffer_ + uWritten, pu8Data, uLength);
		}
		else
		{
			iStatus = iOtaCacheAppend(pstWriter_, pu8Data, uLength);
			if (iStatus != ESP_OK)
			{
				return 0U;
			}
		}
		uWritten += uLength;
		return uLength;
	}

	int available() override { return 0; }
	int read() override { return -1; }
	int peek() override { return -1; }
	void flush() override {}

	size_t uWritten = 0U;
	int iStatus = ESP_OK;

private:
	uint8_t *pu8Buffer_;
	size_t uCapacity_;
	OtaCacheWriter *pstWriter_;
};

static bool bOtaManifestToken(const cJSON *pstItem, char *pcOutput, size_t uCapacity)
{
	if (!cJSON_IsString(pstItem))
	{
		return false;
	}
	const char *pcText = pstItem->valuestring;
	const size_t uLength = strlen(pcText);
	if (uLength == 0U || uLength >= uCapacity || strcmp(pcText, ".") == 0 || strcmp(pcText, "..") == 0)
	{
		return false;
	}
	for (size_t uIndex = 0U; uIndex < uLength; ++uIndex)
	{
		const unsigned char cValue = pcText[uIndex];
		if (!isalnum(cValue) && cValue != '-' && cValue != '_' && cValue != '.')
		{
			return false;
		}
	}
	memcpy(pcOutput, pcText, uLength + 1U);
	return true;
}

static int iOtaManifestParse(const char *pcJson, size_t uLength, OtaManifest *pstManifest)
{
	cJSON *pstRoot = cJSON_ParseWithLengthOpts(pcJson, uLength + 1U, nullptr, true);
	if (pstRoot == nullptr)
	{
		return ESP_ERR_INVALID_RESPONSE;
	}
	const cJSON *pstSize = cJSON_GetObjectItemCaseSensitive(pstRoot, "size");
	const cJSON *pstCrc = cJSON_GetObjectItemCaseSensitive(pstRoot, "crc32");
	const bool bValid = cJSON_IsNumber(pstSize) && pstSize->valuedouble == pstSize->valueint &&
		pstSize->valueint > 0 && bOtaWireAppSizeValid(pstSize->valueint) && cJSON_IsString(pstCrc) &&
		bOtaParseCrc32(pstCrc->valuestring, &pstManifest->u32Crc) &&
		bOtaManifestToken(cJSON_GetObjectItemCaseSensitive(pstRoot, "version"),
						  pstManifest->acVersion, sizeof(pstManifest->acVersion)) &&
		bOtaManifestToken(cJSON_GetObjectItemCaseSensitive(pstRoot, "file"),
						  pstManifest->acFile, sizeof(pstManifest->acFile));
	const size_t uFileLength = strlen(pstManifest->acFile);
	const bool bImage = bValid && uFileLength > 4U &&
		strcmp(pstManifest->acFile + uFileLength - 4U, ".bin") == 0;
	if (bImage)
	{
		pstManifest->u32Size = pstSize->valueint;
	}
	cJSON_Delete(pstRoot);
	return bImage ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

static int iOtaHttpRead(const String &strUrl, const char *pcCa, OtaDownloadSink *pstSink, int iExpected)
{
	NetworkClientSecure stClient;
	stClient.setCACert(pcCa);
	stClient.setHandshakeTimeout(8);
	HTTPClient stHttp;
	stHttp.setConnectTimeout(5000);
	stHttp.setTimeout(6000);
	if (!stHttp.begin(stClient, strUrl))
	{
		return ESP_ERR_INVALID_ARG;
	}
	int iStatus = ESP_ERR_INVALID_RESPONSE;
	if (stHttp.GET() == HTTP_CODE_OK)
	{
		const int iSize = stHttp.getSize();
		if (iExpected >= 0 && iSize >= 0 && iSize != iExpected)
		{
			iStatus = ESP_ERR_INVALID_SIZE;
		}
		else
		{
			const int iRead = stHttp.writeToStream(pstSink);
			iStatus = pstSink->iStatus;
			if (iStatus == ESP_OK && (iRead < 0 ||
				(iExpected >= 0 && pstSink->uWritten != static_cast<size_t>(iExpected)) ||
				(iSize >= 0 && pstSink->uWritten != static_cast<size_t>(iSize))))
			{
				iStatus = ESP_ERR_INVALID_RESPONSE;
			}
		}
	}
	stHttp.end();
	return iStatus;
}

static int iOtaDownload(const OtaDownloadJob *pstJob, OtaDownloadResult *pstResult)
{
	if (WiFi.status() != WL_CONNECTED)
	{
		return ESP_ERR_INVALID_STATE;
	}
	const uint32_t u32Start = millis();
	while (time(nullptr) < 1700000000 && millis() - u32Start < 10000U)
	{
		vTaskDelay(pdMS_TO_TICKS(100));
	}
	if (time(nullptr) < 1700000000)
	{
		return ESP_ERR_TIMEOUT;
	}
	const String strManifest = pstJob->stConfig.acManifestUrl;
	const int iSlash = strManifest.lastIndexOf('/');
	if (!strManifest.startsWith("https://") || iSlash <= 8 ||
		static_cast<size_t>(iSlash + 1) >= strManifest.length() ||
		strManifest.indexOf('?') >= 0 || strManifest.indexOf('#') >= 0)
	{
		return ESP_ERR_INVALID_ARG;
	}
	uint8_t au8Json[1025];
	OtaDownloadSink stJson(au8Json, sizeof(au8Json) - 1U);
	int iStatus = iOtaHttpRead(strManifest, pstJob->stConfig.acRootCa, &stJson, -1);
	if (iStatus != ESP_OK)
	{
		return iStatus;
	}
	au8Json[stJson.uWritten] = 0U;
	iStatus = iOtaManifestParse(reinterpret_cast<const char *>(au8Json), stJson.uWritten,
							   &pstResult->stManifest);
	if (iStatus != ESP_OK)
	{
		return iStatus;
	}

	const OtaManifest *pstManifest = &pstResult->stManifest;
	Serial0.printf("MANIFEST_OK %s %lu CRC32=%08lX\r\n", pstManifest->acVersion,
				   static_cast<unsigned long>(pstManifest->u32Size), static_cast<unsigned long>(pstManifest->u32Crc));
	OtaCacheWriter stWriter;
	iStatus = iOtaCacheBegin(&stWriter, pstJob->pstPartition, pstManifest->u32Size, pstManifest->u32Crc);
	if (iStatus != ESP_OK)
	{
		return iStatus;
	}
	OtaDownloadSink stImage(&stWriter);
	const String strImage = strManifest.substring(0, iSlash + 1) + pstManifest->acFile;
	iStatus = iOtaHttpRead(strImage, pstJob->stConfig.acRootCa, &stImage, pstManifest->u32Size);
	if (iStatus == ESP_OK)
	{
		iStatus = iOtaCacheFinish(&stWriter);
	}
	if (iStatus == ESP_OK)
	{
		pstResult->stCache = stWriter.stCache;
	}
	return iStatus;
}

static void vOtaDownloadWorker(void *)
{
	OtaDownloadResult stResult = {};
	stResult.iStatus = iOtaDownload(&stJob_, &stResult);
	xQueueSend(pstResults_, &stResult, portMAX_DELAY);
	vTaskDelete(nullptr);
}

bool bOtaDownloadBusy()
{
	return bBusy_;
}

int iOtaDownloadStart(const OtaDownloadConfig *pstConfig)
{
	if (bBusy_ || WiFi.status() != WL_CONNECTED)
	{
		return ESP_ERR_INVALID_STATE;
	}
	if (pstConfig->acManifestUrl[0] == '\0' || pstConfig->acRootCa[0] == '\0')
	{
		return ESP_ERR_INVALID_ARG;
	}
	if (pstResults_ == nullptr)
	{
		pstResults_ = xQueueCreate(1, sizeof(OtaDownloadResult));
		if (pstResults_ == nullptr)
		{
			return ESP_ERR_NO_MEM;
		}
	}
	const int iStatus = iOtaRuntimeReserve(&stJob_.pstPartition);
	if (iStatus != ESP_OK)
	{
		return iStatus;
	}
	stJob_.stConfig = *pstConfig;
	if (xTaskCreate(vOtaDownloadWorker, "stm32_https", 8192, nullptr, 1, nullptr) != pdPASS)
	{
		vOtaRuntimeStageFail(ESP_ERR_NO_MEM);
		return ESP_ERR_NO_MEM;
	}
	bBusy_ = true;
	return ESP_OK;
}

void vOtaDownloadPoll()
{
	OtaDownloadResult stResult;
	if (!bBusy_ || xQueueReceive(pstResults_, &stResult, 0) != pdTRUE)
	{
		return;
	}
	bBusy_ = false;
	if (stResult.iStatus != ESP_OK)
	{
		vOtaRuntimeStageFail(stResult.iStatus);
		Serial0.printf("DOWNLOAD_ERROR %s\r\n", esp_err_to_name(stResult.iStatus));
		return;
	}
	if (iOtaRuntimePublish(&stResult.stCache, stResult.stManifest.acVersion) == ESP_OK)
	{
		Serial0.println("DOWNLOAD_READY");
	}
}
