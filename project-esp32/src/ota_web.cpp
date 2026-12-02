#include <Arduino.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include <esp_random.h>
#include <new>
#include "ota_download.h"
#include "ota_runtime.h"
#include "ota_web.h"
#include "ota_web_page.h"
#include "../../shared/ota_wire.h"

struct OtaNetworkSettings
{
	char acSsid[33];
	char acPassword[65];
	OtaDownloadConfig stDownload;
};

struct OtaWebUpload
{
	OtaCacheWriter stWriter;
	int iStatus;
	bool bStarted;
	bool bReserved;
	bool bComplete;
};

static const IPAddress stApIp_(192, 168, 4, 1);
static WebServer stServer_(stApIp_);
static Preferences stNetStorage_;
static OtaNetworkSettings stNetwork_;
static OtaWebUpload stUpload_;
static char acApName_[17];
static char acApPassword_[17];
static bool bNetStorage_;
static bool bApReady_;
static bool bStaConnected_;
static bool bApplyWifi_;
static uint32_t u32WifiSavedAt_;
static const char *apcHeaders_[] = {"Origin", "X-OTA-Size", "X-OTA-CRC32"};

static bool bOtaWebAllowed()
{
	if (!bApReady_ || stServer_.client().localIP() != WiFi.softAPIP())
	{
		return false;
	}
	const String strOrigin = stServer_.header(apcHeaders_[0]);
	return strOrigin.isEmpty() || strOrigin == String("http://") + WiFi.softAPIP().toString();
}

static bool bOtaWebCheckAccess()
{
	if (bOtaWebAllowed())
	{
		return true;
	}
	stServer_.send(403, "application/json", "{\"error\":\"AP access only\"}");
	return false;
}

static void vOtaWebResult(int iStatus)
{
	if (iStatus == ESP_OK)
	{
		stServer_.send(200, "application/json", "{\"ok\":true}");
		return;
	}
	const char *pcError = esp_err_to_name(iStatus);
	char acJson[96];
	snprintf(acJson, sizeof(acJson), "{\"error\":\"%s\"}", pcError);
	const bool bInput = iStatus == ESP_ERR_INVALID_ARG || iStatus == ESP_ERR_INVALID_SIZE ||
		iStatus == ESP_ERR_INVALID_CRC || iStatus == ESP_ERR_INVALID_RESPONSE;
	const int iCode = iStatus == ESP_ERR_INVALID_STATE ? 409 : (bInput ? 400 : 500);
	stServer_.send(iCode, "application/json", acJson);
}

static void vOtaWebStatus()
{
	if (!bOtaWebCheckAccess())
	{
		return;
	}
	OtaRuntimeStatus stStatus;
	vOtaRuntimeStatus(&stStatus);
	const String strStaIp = bStaConnected_ ? WiFi.localIP().toString() : String();
	char acJson[504];
	snprintf(acJson, sizeof(acJson),
			 "{\"phase\":\"%s\",\"error\":%d,\"activeSize\":%lu,\"activeCrc\":\"%08lX\","
			 "\"candidateSize\":%lu,\"candidateCrc\":\"%08lX\",\"version\":\"%s\","
			 "\"sent\":%lu,\"transferSize\":%lu,\"pending\":%s,\"busy\":%s,\"downloading\":%s,"
			 "\"staIp\":\"%s\",\"httpsConfigured\":%s}",
			 stStatus.pcPhase, stStatus.iError, static_cast<unsigned long>(stStatus.u32ActiveSize),
			 static_cast<unsigned long>(stStatus.u32ActiveCrc), static_cast<unsigned long>(stStatus.u32CandidateSize),
			 static_cast<unsigned long>(stStatus.u32CandidateCrc), stStatus.acVersion,
			 static_cast<unsigned long>(stStatus.u32Served), static_cast<unsigned long>(stStatus.u32TransferSize),
			 stStatus.bPending ? "true" : "false", stStatus.bStaging ? "true" : "false",
			 bOtaDownloadBusy() ? "true" : "false", strStaIp.c_str(),
			 stNetwork_.stDownload.acManifestUrl[0] != '\0' && stNetwork_.stDownload.acRootCa[0] != '\0' ?
			 "true" : "false");
	stServer_.sendHeader("Cache-Control", "no-store");
	stServer_.send(200, "application/json", acJson);
}

static bool bOtaWebSize(const String &strSize, uint32_t *pu32Size)
{
	if (strSize.isEmpty() || strSize.length() > 5U)
	{
		return false;
	}
	uint32_t u32Size = 0U;
	for (size_t uIndex = 0U; uIndex < strSize.length(); ++uIndex)
	{
		const char cDigit = strSize[uIndex];
		if (cDigit < '0' || cDigit > '9')
		{
			return false;
		}
		u32Size = u32Size * 10U + cDigit - '0';
	}
	*pu32Size = u32Size;
	return bOtaWireAppSizeValid(u32Size);
}

static int iOtaWebStartUpload(const HTTPUpload *pstUpload)
{
	String strFile = pstUpload->filename;
	strFile.toLowerCase();
	uint32_t u32Size;
	uint32_t u32Crc;
	if (pstUpload->name != "firmware" || !strFile.endsWith(".bin") ||
		!bOtaWebSize(stServer_.header(apcHeaders_[1]), &u32Size) ||
		!bOtaParseCrc32(stServer_.header(apcHeaders_[2]).c_str(), &u32Crc))
	{
		return ESP_ERR_INVALID_ARG;
	}
	const esp_partition_t *pstPartition;
	const int iStatus = iOtaRuntimeReserve(&pstPartition);
	if (iStatus != ESP_OK)
	{
		return iStatus;
	}
	stUpload_.bReserved = true;
	return iOtaCacheBegin(&stUpload_.stWriter, pstPartition, u32Size, u32Crc);
}

static void vOtaWebUploadData()
{
	if (!bOtaWebAllowed())
	{
		return;
	}
	const HTTPUpload &stData = stServer_.upload();
	switch (stData.status)
	{
		case UPLOAD_FILE_START:
			stUpload_.iStatus = stUpload_.bStarted ? ESP_ERR_INVALID_ARG : iOtaWebStartUpload(&stData);
			stUpload_.bStarted = true;
			break;
		case UPLOAD_FILE_WRITE:
			if (stUpload_.bReserved && stUpload_.iStatus == ESP_OK)
			{
				stUpload_.iStatus = iOtaCacheAppend(&stUpload_.stWriter, stData.buf, stData.currentSize);
			}
			break;
		case UPLOAD_FILE_END:
			stUpload_.bComplete = true;
			break;
		case UPLOAD_FILE_ABORTED:
			stUpload_.iStatus = ESP_ERR_INVALID_RESPONSE;
			break;
	}
	vOtaRuntimePoll();
}

static void vOtaWebUploadDone()
{
	if (!bOtaWebCheckAccess())
	{
		return;
	}
	int iStatus = stUpload_.bComplete ? stUpload_.iStatus : ESP_ERR_INVALID_ARG;
	if (iStatus == ESP_OK)
	{
		iStatus = iOtaCacheFinish(&stUpload_.stWriter);
	}
	if (iStatus == ESP_OK)
	{
		iStatus = iOtaRuntimePublish(&stUpload_.stWriter.stCache, "upload");
		stUpload_.bReserved = false;
	}
	if (stUpload_.bReserved)
	{
		vOtaRuntimeStageFail(iStatus);
	}
	stUpload_ = {};
	Serial0.printf("UPLOAD_RESULT %s\r\n", esp_err_to_name(iStatus));
	vOtaWebResult(iStatus);
}

static void vOtaWebSaveNetwork()
{
	if (!bOtaWebCheckAccess())
	{
		return;
	}
	if (bOtaDownloadBusy())
	{
		vOtaWebResult(ESP_ERR_INVALID_STATE);
		return;
	}
	const String strSsid = stServer_.arg("ssid");
	const String strPassword = stServer_.arg("password");
	String strUrl = stServer_.arg("url");
	String strCa = stServer_.arg("ca");
	strUrl.trim();
	strCa.trim();
	const bool bHasUrl = !strUrl.isEmpty();
	if (strSsid.isEmpty() || strSsid.length() >= sizeof(stNetwork_.acSsid) ||
		strPassword.length() >= sizeof(stNetwork_.acPassword) ||
		strUrl.length() >= sizeof(stNetwork_.stDownload.acManifestUrl) ||
		strCa.length() >= sizeof(stNetwork_.stDownload.acRootCa) ||
		(strUrl.isEmpty() != strCa.isEmpty()) ||
		(bHasUrl && (!strUrl.startsWith("https://") || !strCa.startsWith("-----BEGIN CERTIFICATE-----") ||
					!strCa.endsWith("-----END CERTIFICATE-----"))))
	{
		vOtaWebResult(ESP_ERR_INVALID_ARG);
		return;
	}
	OtaNetworkSettings *pstNext = new (std::nothrow) OtaNetworkSettings{};
	if (pstNext == nullptr)
	{
		vOtaWebResult(ESP_ERR_NO_MEM);
		return;
	}
	strSsid.toCharArray(pstNext->acSsid, sizeof(pstNext->acSsid));
	strPassword.toCharArray(pstNext->acPassword, sizeof(pstNext->acPassword));
	strUrl.toCharArray(pstNext->stDownload.acManifestUrl, sizeof(pstNext->stDownload.acManifestUrl));
	strCa.toCharArray(pstNext->stDownload.acRootCa, sizeof(pstNext->stDownload.acRootCa));
	const bool bSaved = bNetStorage_ &&
		stNetStorage_.putBytes("network", pstNext, sizeof(*pstNext)) == sizeof(*pstNext);
	if (bSaved)
	{
		stNetwork_ = *pstNext;
		u32WifiSavedAt_ = millis();
		bApplyWifi_ = true;
	}
	delete pstNext;
	vOtaWebResult(bSaved ? ESP_OK : ESP_FAIL);
}

void vOtaWebBegin()
{
	WiFi.mode(WIFI_AP_STA);
	bNetStorage_ = stNetStorage_.begin("ota_net", false);
	if (bNetStorage_)
	{
		if (stNetStorage_.getBytesLength("network") == sizeof(stNetwork_))
		{
			stNetStorage_.getBytes("network", &stNetwork_, sizeof(stNetwork_));
		}
		if (stNetStorage_.isKey("ap_pass"))
		{
			stNetStorage_.getString("ap_pass", acApPassword_, sizeof(acApPassword_));
		}
	}
	if (strlen(acApPassword_) != sizeof(acApPassword_) - 1U)
	{
		const uint32_t u32Left = esp_random();
		const uint32_t u32Right = esp_random();
		snprintf(acApPassword_, sizeof(acApPassword_), "%08lX%08lX",
				 static_cast<unsigned long>(u32Left), static_cast<unsigned long>(u32Right));
		if (bNetStorage_)
		{
			stNetStorage_.putString("ap_pass", acApPassword_);
		}
	}
	snprintf(acApName_, sizeof(acApName_), "STM32-OTA-%06lX",
			 static_cast<unsigned long>(ESP.getEfuseMac() & 0xFFFFFFULL));
	bApReady_ = WiFi.softAP(acApName_, acApPassword_);
	if (stNetwork_.acSsid[0] != '\0')
	{
		WiFi.begin(stNetwork_.acSsid, stNetwork_.acPassword);
	}
	stServer_.collectHeaders(apcHeaders_, sizeof(apcHeaders_) / sizeof(apcHeaders_[0]));
	stServer_.on("/", HTTP_GET, []()
	{
		if (bOtaWebCheckAccess())
		{
			stServer_.send_P(200, "text/html; charset=utf-8", acOtaWebPage);
		}
	});
	stServer_.on("/api/status", HTTP_GET, vOtaWebStatus);
	stServer_.on("/api/upload", HTTP_POST, vOtaWebUploadDone, vOtaWebUploadData);
	stServer_.on("/api/config", HTTP_POST, vOtaWebSaveNetwork);
	stServer_.on("/api/start", HTTP_POST, []()
	{
		if (bOtaWebCheckAccess())
		{
			vOtaWebResult(iOtaRuntimeStart());
		}
	});
	stServer_.on("/api/download", HTTP_POST, []()
	{
		if (bOtaWebCheckAccess())
		{
			vOtaWebResult(iOtaDownloadStart(&stNetwork_.stDownload));
		}
	});
	if (bApReady_)
	{
		stServer_.begin();
	}
}

void vOtaWebPoll()
{
	stServer_.handleClient();
	if (stUpload_.bStarted)
	{
		if (stUpload_.bReserved)
		{
			vOtaRuntimeStageFail(stUpload_.iStatus == ESP_OK ? ESP_ERR_INVALID_RESPONSE : stUpload_.iStatus);
		}
		stUpload_ = {};
	}
	if (bApplyWifi_ && millis() - u32WifiSavedAt_ >= 700U)
	{
		bApplyWifi_ = false;
		WiFi.disconnect();
		WiFi.begin(stNetwork_.acSsid, stNetwork_.acPassword);
	}
	const bool bConnected = WiFi.status() == WL_CONNECTED;
	if (bConnected && !bStaConnected_)
	{
		configTime(0, 0, "pool.ntp.org", "time.cloudflare.com");
		Serial0.printf("WIFI_CONNECTED %s\r\n", WiFi.localIP().toString().c_str());
	}
	bStaConnected_ = bConnected;
}

void vOtaWebPrintStatus()
{
	OtaRuntimeStatus stStatus;
	vOtaRuntimeStatus(&stStatus);
	Serial0.printf("OTA_STATUS %s ACTIVE=%lu/%08lX CANDIDATE=%lu/%08lX PENDING=%d ERROR=%d\r\n",
				   stStatus.pcPhase, static_cast<unsigned long>(stStatus.u32ActiveSize),
				   static_cast<unsigned long>(stStatus.u32ActiveCrc), static_cast<unsigned long>(stStatus.u32CandidateSize),
				   static_cast<unsigned long>(stStatus.u32CandidateCrc), stStatus.bPending, stStatus.iError);
	if (bApReady_)
	{
		Serial0.printf("OTA_AP SSID=%s PASS=%s URL=http://%s/\r\n", acApName_, acApPassword_,
					   WiFi.softAPIP().toString().c_str());
	}
	else
	{
		Serial0.println("OTA_AP_ERROR");
	}
}
