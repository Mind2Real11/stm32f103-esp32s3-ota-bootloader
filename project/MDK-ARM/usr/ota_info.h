#pragma once

#include "ota_flash.h"

enum
{
	OtaInfoNeedUpdate = 1,
	OtaInfoUpdating,
	OtaInfoAppValid
};

enum
{
	OtaInfoNoRecord = -1,
	OtaInfoInvalidArgument = -2,
	OtaInfoNotUpdating = -3,
	OtaInfoFull = -4
};

typedef struct
{
	uint16_t u16State;
	OtaFlashImage stImage;
} OtaInfo;

/* 读出最近一条已提交且记录 CRC 正确的状态。 */
int iOtaInfoRead(OtaInfo *pstInfo);

/* App 收到更新通知后，在复位前写入 NEED_UPDATE。 */
int iOtaInfoRequestUpdate(const OtaFlashImage *pstImage);

/* 擦除 App 前保存 UPDATING 和 ESP32 告知的镜像信息。 */
int iOtaInfoBeginUpdate(const OtaFlashImage *pstImage);

/* 用 UPDATING 记录校验 App Flash，然后追加 APP_VALID。 */
int iOtaInfoCommitApp(void);
