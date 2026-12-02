#include <Arduino.h>
#include <Preferences.h>
#include "ota_runtime.h"
#include "../../shared/ota_wire.h"

enum
{
	OtaSlotNone = UINT8_MAX,
	OtaSelectionMagic = 0x31534C4FU,
	OtaNotifyInterval = 700,
	OtaPinnedCandidate = 1,
	OtaPinnedActive = 2
};

enum
{
	OtaLinkIdle = 0,
	OtaLinkCheck,
	OtaLinkNotify
};

struct OtaSelection
{
	uint32_t u32Magic;
	uint32_t u32CandidateSize;
	uint32_t u32CandidateCrc;
	uint8_t u8Active;
	uint8_t u8Candidate;
	uint8_t u8Pending;
	uint8_t u8Reserved;
	char acVersion[24];
};

static Preferences stPreferences_;
static OtaCache astSlots_[2];
static bool abValid_[2];
static OtaSelection stSelection_;
static OtaWireParser stParser_;
static uint8_t u8StageSlot_ = OtaSlotNone;
static uint8_t u8LinkMode_;
static uint32_t u32LinkStart_;
static uint32_t u32LinkLast_;
static uint32_t u32LastBootFrame_;
static uint32_t u32Served_;
static const char *pcPhase_ = "idle";
static int iError_;

static void vOtaPhase(const char *pcPhase, int iError = ESP_OK)
{
	pcPhase_ = pcPhase;
	iError_ = iError;
}

static bool bOtaSave(const OtaSelection *pstSelection)
{
	if (stPreferences_.putBytes("selection", pstSelection, sizeof(*pstSelection)) != sizeof(*pstSelection))
	{
		vOtaPhase("state_error", ESP_FAIL);
		return false;
	}
	stSelection_ = *pstSelection;
	return true;
}

static const OtaCache *pstOtaSlot(uint8_t u8Slot)
{
	return u8Slot < 2U && abValid_[u8Slot] ? &astSlots_[u8Slot] : nullptr;
}

static const OtaCache *pstOtaCandidate()
{
	const OtaCache *pstCache = pstOtaSlot(stSelection_.u8Candidate);
	return pstCache != nullptr && pstCache->u32ImageSize == stSelection_.u32CandidateSize &&
		pstCache->u32ImageCrc32 == stSelection_.u32CandidateCrc ? pstCache : nullptr;
}

static const OtaCache *pstOtaServing()
{
	return stSelection_.u8Pending == OtaPinnedCandidate ?
		pstOtaCandidate() : pstOtaSlot(stSelection_.u8Active);
}

static void vOtaSchedule(uint8_t u8Mode)
{
	u8LinkMode_ = u8Mode;
	u32LinkStart_ = millis();
	u32LinkLast_ = u32LinkStart_ - OtaNotifyInterval;
	vOtaPhase(u8Mode == OtaLinkCheck ? "checking_stm32" : "notifying");
}

void vOtaRuntimeBegin(const uint8_t *pu8Seed, uint32_t u32SeedSize)
{
	for (uint8_t u8Slot = 0; u8Slot < 2U; ++u8Slot)
	{
		abValid_[u8Slot] = iOtaCacheOpen(&astSlots_[u8Slot], u8Slot) == ESP_OK;
	}
	const bool bStorage = stPreferences_.begin("stm32_ota", false);
	const bool bSaved = bStorage &&
		stPreferences_.getBytesLength("selection") == sizeof(stSelection_) &&
		stPreferences_.getBytes("selection", &stSelection_, sizeof(stSelection_)) == sizeof(stSelection_) &&
		stSelection_.u32Magic == OtaSelectionMagic;
	if (!bSaved)
	{
		stSelection_ = {};
		stSelection_.u32Magic = OtaSelectionMagic;
		stSelection_.u8Active = OtaSlotNone;
		stSelection_.u8Candidate = OtaSlotNone;
	}
	stSelection_.acVersion[sizeof(stSelection_.acVersion) - 1U] = '\0';
	if (stSelection_.u8Pending)
	{
		if (pstOtaServing() != nullptr)
		{
			vOtaSchedule(OtaLinkCheck);
		}
		else
		{
			vOtaPhase("pinned_cache_error", ESP_ERR_INVALID_CRC);
		}
		return;
	}

	OtaSelection stNext = stSelection_;
	if (pstOtaSlot(stNext.u8Active) == nullptr)
	{
		if (!abValid_[0] && !abValid_[1])
		{
			abValid_[0] = iOtaCacheSeed(&astSlots_[0], pu8Seed, u32SeedSize) == ESP_OK;
		}
		stNext.u8Active = abValid_[0] ? 0U : (abValid_[1] ? 1U : static_cast<uint8_t>(OtaSlotNone));
	}
	if (pstOtaCandidate() == nullptr || stNext.u8Candidate == stNext.u8Active)
	{
		stNext.u8Candidate = OtaSlotNone;
		stNext.acVersion[0] = '\0';
	}
	if (!bSaved || stNext.u8Active != stSelection_.u8Active ||
		stNext.u8Candidate != stSelection_.u8Candidate)
	{
		if (!bOtaSave(&stNext))
		{
			return;
		}
	}
	if (pstOtaCandidate() != nullptr)
	{
		vOtaPhase("candidate_ready");
	}
}

int iOtaRuntimeReserve(const esp_partition_t **ppstPartition)
{
	if (stSelection_.u8Pending || u8StageSlot_ != OtaSlotNone || !stPreferences_.isKey("selection"))
	{
		return ESP_ERR_INVALID_STATE;
	}
	const uint8_t u8Slot = stSelection_.u8Active == 0U ? 1U : 0U;
	if (astSlots_[u8Slot].pstPartition == nullptr)
	{
		return ESP_ERR_NOT_FOUND;
	}
	if (stSelection_.u8Candidate == u8Slot)
	{
		OtaSelection stNext = stSelection_;
		stNext.u8Candidate = OtaSlotNone;
		stNext.acVersion[0] = '\0';
		if (!bOtaSave(&stNext))
		{
			return ESP_FAIL;
		}
	}
	abValid_[u8Slot] = false;
	u8StageSlot_ = u8Slot;
	*ppstPartition = astSlots_[u8Slot].pstPartition;
	vOtaPhase("staging");
	return ESP_OK;
}

int iOtaRuntimePublish(const OtaCache *pstCache, const char *pcVersion)
{
	if (u8StageSlot_ >= 2U || pstCache->pstPartition != astSlots_[u8StageSlot_].pstPartition)
	{
		vOtaRuntimeStageFail(ESP_ERR_INVALID_STATE);
		return ESP_ERR_INVALID_STATE;
	}
	OtaSelection stNext = stSelection_;
	stNext.u8Candidate = u8StageSlot_;
	stNext.u32CandidateSize = pstCache->u32ImageSize;
	stNext.u32CandidateCrc = pstCache->u32ImageCrc32;
	snprintf(stNext.acVersion, sizeof(stNext.acVersion), "%s", pcVersion);
	astSlots_[u8StageSlot_] = *pstCache;
	abValid_[u8StageSlot_] = true;
	u8StageSlot_ = OtaSlotNone;
	if (!bOtaSave(&stNext))
	{
		return ESP_FAIL;
	}
	vOtaPhase("candidate_ready");
	return ESP_OK;
}

void vOtaRuntimeStageFail(int iError)
{
	u8StageSlot_ = OtaSlotNone;
	vOtaPhase("stage_error", iError);
}

int iOtaRuntimeStart(bool bAllowActive)
{
	if (u8StageSlot_ != OtaSlotNone)
	{
		return ESP_ERR_INVALID_STATE;
	}
	if (stSelection_.u8Pending)
	{
		if (pstOtaServing() == nullptr)
		{
			return ESP_ERR_INVALID_CRC;
		}
		if (u8LinkMode_ != OtaLinkIdle ||
			((strcmp(pcPhase_, "bootloader") == 0 || strcmp(pcPhase_, "transferring") == 0) &&
			 millis() - u32LastBootFrame_ < 2000U))
		{
			return ESP_OK;
		}
		vOtaSchedule(OtaLinkCheck);
		return ESP_OK;
	}

	OtaSelection stNext = stSelection_;
	if (pstOtaCandidate() == nullptr)
	{
		if (!bAllowActive)
		{
			return ESP_ERR_NOT_FOUND;
		}
		const OtaCache *pstCache = pstOtaSlot(stSelection_.u8Active);
		if (pstCache == nullptr)
		{
			return ESP_ERR_NOT_FOUND;
		}
		stNext.u8Candidate = stNext.u8Active;
		stNext.u32CandidateSize = pstCache->u32ImageSize;
		stNext.u32CandidateCrc = pstCache->u32ImageCrc32;
	}
	stNext.u8Pending = OtaPinnedCandidate;
	if (!bOtaSave(&stNext))
	{
		return ESP_FAIL;
	}
	u32Served_ = 0U;
	vOtaSchedule(OtaLinkNotify);
	return ESP_OK;
}

static void vOtaSend(const OtaWireFrame *pstFrame)
{
	uint8_t au8Frame[OtaWireMaxFrame];
	const uint16_t u16Size = u16OtaWireEncode(au8Frame, pstFrame);
	Serial1.write(au8Frame, u16Size);
}

static void vOtaSendImage(uint8_t u8Type, const OtaCache *pstCache)
{
	uint8_t au8Payload[OtaWireImageSize];
	vOtaWirePutWord(au8Payload, pstCache->u32ImageSize);
	vOtaWirePutWord(au8Payload + OtaWireOffsetSize, pstCache->u32ImageCrc32);
	const OtaWireFrame stFrame = {u8Type, sizeof(au8Payload), au8Payload};
	vOtaSend(&stFrame);
}

static bool bOtaImageMatches(const OtaWireFrame *pstFrame, const OtaCache *pstCache)
{
	return pstFrame->u16Length == OtaWireImageSize &&
		u32OtaWireGetWord(pstFrame->pu8Payload) == pstCache->u32ImageSize &&
		u32OtaWireGetWord(pstFrame->pu8Payload + OtaWireOffsetSize) == pstCache->u32ImageCrc32;
}

static void vOtaSendBlock(const OtaCache *pstCache, uint32_t u32Offset)
{
	if (u32Offset >= pstCache->u32ImageSize || u32Offset % OtaWireBlockSize != 0U)
	{
		return;
	}
	uint8_t au8Payload[OtaWireMaxPayload];
	const uint32_t u32Remaining = pstCache->u32ImageSize - u32Offset;
	const uint32_t u32Size = u32Remaining < OtaWireBlockSize ?
		u32Remaining : static_cast<uint32_t>(OtaWireBlockSize);
	const int iStatus = iOtaCacheRead(pstCache, u32Offset, au8Payload + OtaWireOffsetSize, u32Size);
	if (iStatus != ESP_OK)
	{
		vOtaPhase("cache_read_error", iStatus);
		return;
	}
	if (u32Offset == 0U)
	{
		Serial0.println("FIRST_BLOCK_REQUEST");
	}
	vOtaWirePutWord(au8Payload, u32Offset);
	const OtaWireFrame stFrame = {OtaWireData, static_cast<uint16_t>(OtaWireOffsetSize + u32Size), au8Payload};
	vOtaSend(&stFrame);
	u32Served_ = u32Offset + u32Size;
	vOtaPhase("transferring");
}

static void vOtaDone()
{
	u8LinkMode_ = OtaLinkIdle;
	if (stSelection_.u8Pending)
	{
		OtaSelection stNext = stSelection_;
		if (stNext.u8Pending == OtaPinnedCandidate)
		{
			stNext.u8Active = stNext.u8Candidate;
			stNext.u8Candidate = OtaSlotNone;
			stNext.acVersion[0] = '\0';
		}
		stNext.u8Pending = 0U;
		if (!bOtaSave(&stNext))
		{
			return;
		}
	}
	vOtaPhase("app_valid");
	Serial0.println("UPDATE_DONE APP_VALID");
}

static void vOtaHandleFrame(const OtaWireFrame *pstFrame)
{
	const OtaCache *pstCache = pstOtaServing();
	if (pstCache == nullptr)
	{
		return;
	}
	switch (pstFrame->u8Type)
	{
		case OtaWireHello:
			if (pstFrame->u16Length == 0U)
			{
				if (!stSelection_.u8Pending)
				{
					OtaSelection stNext = stSelection_;
					stNext.u8Pending = OtaPinnedActive;
					if (!bOtaSave(&stNext))
					{
						return;
					}
				}
				u8LinkMode_ = OtaLinkIdle;
				u32LastBootFrame_ = millis();
				u32Served_ = 0U;
				vOtaPhase("bootloader");
				Serial0.println("BOOT_HELLO");
				vOtaSendImage(OtaWireManifest, pstCache);
			}
			break;
		case OtaWireAccepted:
			if (bOtaImageMatches(pstFrame, pstCache))
			{
				u8LinkMode_ = OtaLinkIdle;
				vOtaPhase("need_update");
				Serial0.println("NEED_UPDATE_SAVED");
			}
			break;
		case OtaWireRead:
			if (pstFrame->u16Length == OtaWireOffsetSize)
			{
				u8LinkMode_ = OtaLinkIdle;
				u32LastBootFrame_ = millis();
				vOtaSendBlock(pstCache, u32OtaWireGetWord(pstFrame->pu8Payload));
			}
			break;
		case OtaWireStatus:
			if (u8LinkMode_ == OtaLinkCheck && pstFrame->u16Length == OtaWireImageSize)
			{
				if (bOtaImageMatches(pstFrame, pstCache))
				{
					vOtaDone();
				}
				else
				{
					vOtaSchedule(OtaLinkNotify);
				}
			}
			break;
		case OtaWireDone:
			if (bOtaImageMatches(pstFrame, pstCache))
			{
				vOtaDone();
			}
			break;
		case OtaWireFailure:
			if (pstFrame->u16Length == OtaWireOffsetSize)
			{
				u8LinkMode_ = OtaLinkIdle;
				vOtaPhase("stm32_error", static_cast<int32_t>(u32OtaWireGetWord(pstFrame->pu8Payload)));
				Serial0.printf("UPDATE_ERROR %d\r\n", iError_);
			}
			break;
	}
}

void vOtaRuntimePoll()
{
	while (Serial1.available())
	{
		OtaWireFrame stFrame;
		if (bOtaWireReceiveByte(&stParser_, static_cast<uint8_t>(Serial1.read()), millis(), &stFrame))
		{
			vOtaHandleFrame(&stFrame);
		}
	}
	if (u8LinkMode_ == OtaLinkIdle)
	{
		return;
	}
	const uint32_t u32Now = millis();
	if (u8LinkMode_ == OtaLinkCheck && u32Now - u32LinkStart_ >= 1600U)
	{
		vOtaSchedule(OtaLinkNotify);
		return;
	}
	if (u32Now - u32LinkStart_ >= 8000U)
	{
		u8LinkMode_ = OtaLinkIdle;
		vOtaPhase("notify_timeout", ESP_ERR_TIMEOUT);
		Serial0.println("UPDATE_NOTIFY_TIMEOUT");
		return;
	}
	if (u32Now - u32LinkLast_ >= OtaNotifyInterval)
	{
		u32LinkLast_ = u32Now;
		const OtaCache *pstCache = pstOtaServing();
		if (pstCache == nullptr)
		{
			u8LinkMode_ = OtaLinkIdle;
			vOtaPhase("pinned_cache_error", ESP_ERR_INVALID_CRC);
		}
		else if (u8LinkMode_ == OtaLinkCheck)
		{
			const OtaWireFrame stQuery = {OtaWireStatusQuery, 0U, nullptr};
			vOtaSend(&stQuery);
		}
		else
		{
			vOtaSendImage(OtaWireNotify, pstCache);
		}
	}
}

void vOtaRuntimeStatus(OtaRuntimeStatus *pstStatus)
{
	*pstStatus = {};
	const OtaCache *pstActive = pstOtaSlot(stSelection_.u8Active);
	const OtaCache *pstCandidate = pstOtaCandidate();
	const OtaCache *pstServing = pstOtaServing();
	if (pstActive != nullptr)
	{
		pstStatus->u32ActiveSize = pstActive->u32ImageSize;
		pstStatus->u32ActiveCrc = pstActive->u32ImageCrc32;
	}
	if (pstCandidate != nullptr)
	{
		pstStatus->u32CandidateSize = pstCandidate->u32ImageSize;
		pstStatus->u32CandidateCrc = pstCandidate->u32ImageCrc32;
	}
	if (pstCandidate != nullptr)
	{
		snprintf(pstStatus->acVersion, sizeof(pstStatus->acVersion), "%s", stSelection_.acVersion);
	}
	pstStatus->u32Served = u32Served_;
	if (stSelection_.u8Pending && pstServing != nullptr)
	{
		pstStatus->u32TransferSize = pstServing->u32ImageSize;
	}
	pstStatus->bPending = stSelection_.u8Pending != 0U;
	pstStatus->bStaging = u8StageSlot_ != OtaSlotNone;
	pstStatus->pcPhase = pcPhase_;
	pstStatus->iError = iError_;
}
