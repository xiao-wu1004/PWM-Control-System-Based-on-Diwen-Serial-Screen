#pragma once
#include <stdint.h>

void DWIN_RX_FromRingAndApply(void);
void DWIN_FlushIfNeeded(void);

void DWIN_RefreshAll_ALL_U0U1(void);

/* Touch build helper（保持你原代码的分层/函数体不变） */
void DWIN_BuildTouchCtl(uint16_t page, uint8_t order, uint8_t keycode, uint16_t enable01, uint8_t out14[14]);
void DWIN_BuildReadB0(uint8_t out7[7]);
