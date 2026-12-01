#pragma once

enum
{
	BootDecisionStay = 0,
	BootDecisionEnterApp
};

/* 根据 OTA Info 和 App Flash 内容决定启动路径。 */
int iBootDecide(void);
