#include <Arduino.h>
#include "ota_download.h"
#include "ota_runtime.h"
#include "ota_web.h"
#include "../../shared/ota_wire.h"

extern const uint8_t au8Stm32ImageStart[] asm("_binary_stm32_app_bin_start");
extern const uint8_t au8Stm32ImageEnd[] asm("_binary_stm32_app_bin_end");

void setup()
{
	Serial0.begin(OtaWireBaudRate);
	Serial1.begin(OtaWireBaudRate, SERIAL_8N1, 18, 17);
	const uint32_t u32SeedSize = reinterpret_cast<uintptr_t>(au8Stm32ImageEnd) -
		reinterpret_cast<uintptr_t>(au8Stm32ImageStart);
	vOtaRuntimeBegin(au8Stm32ImageStart, u32SeedSize);
	vOtaWebBegin();
	Serial0.println("i: status and AP, u: start or resume STM32 update");
	vOtaWebPrintStatus();
}

void loop()
{
	while (Serial0.available())
	{
		const int iCommand = Serial0.read();
		if (iCommand == 'i')
		{
			vOtaWebPrintStatus();
		}
		else if (iCommand == 'u')
		{
			Serial0.printf("UPDATE_START %s\r\n", esp_err_to_name(iOtaRuntimeStart(true)));
		}
	}
	vOtaRuntimePoll();
	vOtaDownloadPoll();
	vOtaWebPoll();
	delay(1);
}
