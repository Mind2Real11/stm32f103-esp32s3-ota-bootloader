#include "ota_uart.h"
#include "usart.h"

enum
{
	OtaUartReceiving = 1,
	OtaUartReady,
	OtaUartRxError
};

static uint8_t au8Frame_[OtaWireMaxFrame];
static OtaWireParser stParser_;
static volatile uint16_t u16FrameSize_;
static volatile uint16_t u16Cursor_;
static volatile uint8_t u8State_;

static void vOtaUartArm(void)
{
	u8State_ = OtaUartReceiving;
	if (HAL_UARTEx_ReceiveToIdle_IT(&huart1, au8Frame_, sizeof(au8Frame_)) != HAL_OK)
	{
		u8State_ = OtaUartRxError;
	}
}

bool bOtaUartReceive(OtaWireFrame *pstFrame)
{
	const uint8_t u8State = u8State_;
	if (u8State == OtaUartReceiving)
	{
		return false;
	}
	if (u8State == OtaUartReady)
	{
		__DMB();
		while (u16Cursor_ < u16FrameSize_)
		{
			const uint8_t u8Byte = au8Frame_[u16Cursor_++];
			if (bOtaWireReceiveByte(&stParser_, u8Byte, HAL_GetTick(), pstFrame))
			{
				/* 主循环发送下一条请求前，先重新准备接收。 */
				if (u16Cursor_ == u16FrameSize_)
				{
					vOtaUartArm();
				}
				return true;
			}
		}
	}
	else if (u8State == OtaUartRxError)
	{
		(void)HAL_UART_AbortReceive(&huart1);
		__HAL_UART_CLEAR_OREFLAG(&huart1);
		stParser_.u16Used = 0U;
	}

	vOtaUartArm();
	return false;
}

bool bOtaUartSend(const OtaWireFrame *pstFrame)
{
	uint8_t au8Tx[OtaWireMaxFrame];
	const uint16_t u16Length = u16OtaWireEncode(au8Tx, pstFrame);
	return u16Length != 0U && HAL_UART_Transmit(&huart1, au8Tx, u16Length, 50U) == HAL_OK;
}

void HAL_UARTEx_RxEventCallback(UART_HandleTypeDef *pstUart, uint16_t u16Size)
{
	if (pstUart == &huart1 && u8State_ == OtaUartReceiving)
	{
		u16Cursor_ = 0U;
		u16FrameSize_ = u16Size;
		__DMB();
		u8State_ = OtaUartReady;
	}
}

void HAL_UART_ErrorCallback(UART_HandleTypeDef *pstUart)
{
	if (pstUart == &huart1)
	{
		u8State_ = OtaUartRxError;
	}
}
