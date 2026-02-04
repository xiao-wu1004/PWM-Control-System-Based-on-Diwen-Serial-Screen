#include "../Inc/bsp_uart0.h"

#include "CH59x_common.h"
#include <string.h>

void UART0_Init(void)
{
    GPIOB_SetBits(bTXD0);
    GPIOB_ModeCfg(bTXD0, GPIO_ModeOut_PP_5mA);  // PB7 TXD0
    // GPIOB_ModeCfg(bRXD0,GPIO_ModeIN_PU);
    UART0_DefInit();
}

void U0_PrintStr(const char *s)
{
    UART0_SendString((uint8_t *)s, (uint16_t)strlen(s));
}

static void U0_PrintHex8(uint8_t b)
{
    static const char hex[] = "0123456789ABCDEF";
    uint8_t out[3];
    out[0] = hex[b >> 4];
    out[1] = hex[b & 0x0F];
    out[2] = ' ';
    UART0_SendString(out, 3);
}

void U0_PrintHexBuf(const uint8_t *buf, uint16_t len)
{
    for (uint16_t i = 0; i < len; i++) U0_PrintHex8(buf[i]);
}
