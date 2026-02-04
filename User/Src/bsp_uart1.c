#include "../Inc/../Inc/bsp_uart1.h"

#include "CH59x_common.h"

/* ================== UART1 RX ring buffer（关键） ================== */
#define U1_RX_RING_SZ 256u  // 必须 2 的幂
static volatile uint8_t u1_rx_ring[U1_RX_RING_SZ];
static volatile uint16_t u1_rx_w = 0, u1_rx_r = 0;
static volatile uint32_t u1_overflow = 0;

static inline void u1_rx_push(uint8_t b)
{
    uint16_t nw = (uint16_t)((u1_rx_w + 1u) & (U1_RX_RING_SZ - 1u));
    if (nw == u1_rx_r)
    {
        u1_overflow++;
        return;
    }  // 满了丢
    u1_rx_ring[u1_rx_w] = b;
    u1_rx_w = nw;
}

uint8_t u1_rx_pop(uint8_t *b)
{
    if (u1_rx_r == u1_rx_w) return 0;
    *b = u1_rx_ring[u1_rx_r];
    u1_rx_r = (uint16_t)((u1_rx_r + 1u) & (U1_RX_RING_SZ - 1u));
    return 1;
}

/* ================== UART1 非阻塞发送（绝不等待） ================== */
uint8_t UART1_SendByte_NB(uint8_t b)
{
    if (R8_UART1_TFC != UART_FIFO_SIZE)
    {
        R8_UART1_THR = b;
        return 1;
    }
    return 0;
}

/* 尝试发送 buf，从 offset 开始；返回新 offset（=len 表示发完） */
uint8_t UART1_SendBuf_NB_Progress(const uint8_t *buf, uint8_t len, uint8_t offset)
{
    while (offset < len)
    {
        if (!UART1_SendByte_NB(buf[offset]))
            break;
        offset++;
    }
    return offset;
}

/* ================== 外设初始化 ================== */
void UART1_Init_IRQ_RX(void)
{
    GPIOA_SetBits(bRXD1);
    GPIOA_SetBits(bTXD1);
    GPIOA_ModeCfg(bRXD1, GPIO_ModeIN_PU);       // RXD1 上拉输入 PA8
    GPIOA_ModeCfg(bTXD1, GPIO_ModeOut_PP_5mA);  // TXD1 推挽输出 PA9
    UART1_DefInit();

    /* 及时响应：1字节触发（中断频率高但115200完全OK） */
    UART1_ByteTrigCfg(UART_1BYTE_TRIG);

    UART1_INTCfg(ENABLE, RB_IER_RECV_RDY | RB_IER_LINE_STAT);
    PFIC_EnableIRQ(UART1_IRQn);
}

/* ================== IRQ：UART1（按官方方式取flag） ================== */
__INTERRUPT
__HIGH_CODE
void UART1_IRQHandler(void)
{
    switch (UART1_GetITFlag())
    {
        case UART_II_LINE_STAT:
            (void)UART1_GetLinSTA();
            break;

        case UART_II_RECV_RDY:
        case UART_II_RECV_TOUT:
            while (R8_UART1_RFC)
            {
                u1_rx_push(UART1_RecvByte());
            }
            break;

        default:
            break;
    }
}
