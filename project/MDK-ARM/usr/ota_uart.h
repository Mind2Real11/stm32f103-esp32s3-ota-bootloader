#pragma once

#include "../../../shared/ota_wire.h"

bool bOtaUartReceive(OtaWireFrame *pstFrame);
bool bOtaUartSend(const OtaWireFrame *pstFrame);
