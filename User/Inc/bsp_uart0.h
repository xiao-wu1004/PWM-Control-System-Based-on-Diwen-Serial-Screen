#pragma once
#include <stdint.h>

void UART0_Init(void);

void U0_PrintStr(const char *s);
void U0_PrintHexBuf(const uint8_t *buf, uint16_t len);
