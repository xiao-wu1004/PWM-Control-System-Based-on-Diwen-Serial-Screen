#pragma once
#include <stdint.h>

/* 由 DWIN RX 解析调用：拿到 0xB0 返回值 */
void Touch_OnB0Readback(uint16_t val);

void Touch_RequestLock(uint8_t lock1);
void Touch_Task(void);
