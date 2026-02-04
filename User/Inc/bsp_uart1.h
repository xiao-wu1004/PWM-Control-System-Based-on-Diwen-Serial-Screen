#pragma once
#include <stdint.h>

void UART1_Init_IRQ_RX(void);

/* ring pop：给 DWIN_RX_FromRingAndApply 用 */
uint8_t u1_rx_pop(uint8_t *b);

/* NB TX：给 Touch / Flush 用 */
uint8_t UART1_SendByte_NB(uint8_t b);
uint8_t UART1_SendBuf_NB_Progress(const uint8_t *buf, uint8_t len, uint8_t offset);
