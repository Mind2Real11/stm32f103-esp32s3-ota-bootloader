#pragma once

enum
{
	BootJumpAppInvalid = 1,
	BootJumpInvalidContext,
	BootJumpClockResetFailed
};

/* HAL_Init 后在中断开启的特权线程模式调用。跳转成功时不返回。 */
int iBootJumpToApp(void);
