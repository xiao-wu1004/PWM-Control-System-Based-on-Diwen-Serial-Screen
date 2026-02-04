#include "../Inc/../Inc/bsp_uart1.h"

#include "CH59x_common.h"

/* ================== UART1 RX ring buffer（关键） ==================
 *
 * 设计目标：
 *  1) UART1 RX 使用中断接收，ISR 里只做“尽快搬运字节到 ring”
 *  2) 主循环/协议层再从 ring 里取数据做帧解析（避免 ISR 里做复杂逻辑）
 *  3) 全程无 delay，保证“屏幕/协议输入”响应及时
 *
 * 关键点：
 *  - ring 大小必须是 2 的幂（这里 256），这样取模可以用 &(SZ-1) 提速
 *  - 写指针 u1_rx_w、读指针 u1_rx_r 均在 [0, SZ-1] 循环
 *  - 满了就丢（只计数 u1_overflow），不会阻塞 ISR
 */
#define U1_RX_RING_SZ 256u  // 必须 2 的幂

/* ring 缓冲：volatile 的原因：
 *  - u1_rx_w/u1_rx_r 在 ISR 和主循环并发访问
 *  - volatile 确保编译器不把它们缓存到寄存器导致“读不到最新值”
 *
 * 注意：
 *  - 这里的“并发安全”依赖于：w/r 都是 16-bit，且单次读写是原子的（一般 MCU 上成立）
 *  - 如果你后续把 w/r 改成 32-bit 或者编译器/架构不保证原子，需加临界区保护
 */
static volatile uint8_t  u1_rx_ring[U1_RX_RING_SZ];
static volatile uint16_t u1_rx_w = 0, u1_rx_r = 0;
static volatile uint32_t u1_overflow = 0;   // 统计 ring 满导致的丢字节次数（调试用）

/*********************************************************************
 * @fn      u1_rx_push
 *
 * @brief   往 UART1 RX ring 写入 1 字节（仅供 ISR 使用）
 *
 * @details
 *  - 计算 next write index： (w+1) & (SZ-1)
 *  - 若 next == r 表示 ring 满：丢弃该字节并计数 overflow
 *  - 不阻塞、不等待：保证 ISR 足够短
 *
 * @param   b   - 接收到的字节
 *
 * @return  none
 *********************************************************************/
static inline void u1_rx_push(uint8_t b)
{
    uint16_t nw = (uint16_t)((u1_rx_w + 1u) & (U1_RX_RING_SZ - 1u));
    if (nw == u1_rx_r)
    {
        /* ring 满：丢字节（宁可丢也不能卡 ISR） */
        u1_overflow++;
        return;
    }
    u1_rx_ring[u1_rx_w] = b;
    u1_rx_w = nw;
}

/*********************************************************************
 * @fn      u1_rx_pop
 *
 * @brief   从 UART1 RX ring 取出 1 字节（供主循环/协议解析层使用）
 *
 * @details
 *  - 当 r == w 表示 ring 空：返回 0
 *  - 否则读出 ring[r]，推进 r，并返回 1
 *
 * @param   b   - [out] 取出的字节写入 *b
 *
 * @return  1 = 成功取到字节
 *          0 = ring 为空
 *********************************************************************/
uint8_t u1_rx_pop(uint8_t *b)
{
    if (u1_rx_r == u1_rx_w) return 0;
    *b = u1_rx_ring[u1_rx_r];
    u1_rx_r = (uint16_t)((u1_rx_r + 1u) & (U1_RX_RING_SZ - 1u));
    return 1;
}

/* ================== UART1 非阻塞发送（绝不等待） ==================
 *
 * 设计目标：
 *  - 发送端不允许阻塞等待 FIFO 空位（否则会拖慢主循环，影响“触摸输入/协议解析”）
 *  - 采用“能写就写，写不进去就返回 0，下次再 pump”的方式
 *
 * 注意：
 *  - 这是“字节级非阻塞”，适合配合上层的状态机发送（比如 Touch_TxPump / DWIN_FlushIfNeeded）
 */

/*********************************************************************
 * @fn      UART1_SendByte_NB
 *
 * @brief   非阻塞发送 1 字节到 UART1 TX FIFO
 *
 * @details
 *  - 若 TX FIFO 未满：写 THR，返回 1
 *  - 若 TX FIFO 已满：不等待，返回 0
 *
 * @param   b   - 要发送的字节
 *
 * @return  1 = 成功写入 FIFO
 *          0 = FIFO 满，本次未写入
 *********************************************************************/
uint8_t UART1_SendByte_NB(uint8_t b)
{
    if (R8_UART1_TFC != UART_FIFO_SIZE)
    {
        R8_UART1_THR = b;
        return 1;
    }
    return 0;
}

/*********************************************************************
 * @fn      UART1_SendBuf_NB_Progress
 *
 * @brief   非阻塞推进发送：从 offset 开始尽量发送，返回新的 offset
 *
 * @details
 *  - 调用者维护一个 offset（已发送字节数）
 *  - 本函数会在 FIFO 有空位时不断写入，直到：
 *      a) 发送完（offset == len），或
 *      b) FIFO 满（写不进去）
 *  - 典型用法：
 *      sent = UART1_SendBuf_NB_Progress(buf, len, sent);
 *      if (sent >= len) -> 完成
 *
 * @param   buf    - 待发送缓冲区
 * @param   len    - 待发送长度
 * @param   offset - 当前已发送进度（0..len）
 *
 * @return  新的 offset（==len 表示已发完）
 *********************************************************************/
uint8_t UART1_SendBuf_NB_Progress(const uint8_t *buf, uint8_t len, uint8_t offset)
{
    while (offset < len)
    {
        if (!UART1_SendByte_NB(buf[offset]))
            break;  // FIFO 满，留到下次继续
        offset++;
    }
    return offset;
}

/* ================== 外设初始化 ==================
 *
 * UART1 用于：
 *  - DWIN 屏幕通信（PA8 RX / PA9 TX）
 *  - RX：中断 + ring，主循环解析
 *  - TX：既支持 UART1_SendString（阻塞）也支持 NB 发送（推荐给实时关键路径）
 *
 * 关键配置：
 *  - RXD1 上拉输入（GPIO_ModeIN_PU）
 *  - TXD1 推挽输出
 *  - 1-byte 触发中断：提高响应（每字节进 ISR，但 115200 足够）
 *  - 开启接收就绪 + 线状态中断
 */
void UART1_Init_IRQ_RX(void)
{
    /* 空闲态拉高 */
    GPIOA_SetBits(bRXD1);
    GPIOA_SetBits(bTXD1);

    /* PA8: RX 输入上拉，防止悬空干扰 */
    GPIOA_ModeCfg(bRXD1, GPIO_ModeIN_PU);       // RXD1 上拉输入 PA8

    /* PA9: TX 推挽输出 */
    GPIOA_ModeCfg(bTXD1, GPIO_ModeOut_PP_5mA);  // TXD1 推挽输出 PA9

    /* UART1 默认初始化（波特率等由库默认/或你工程配置决定） */
    UART1_DefInit();

    /* 及时响应：1字节触发（中断频率高但115200完全OK） */
    UART1_ByteTrigCfg(UART_1BYTE_TRIG);

    /* 打开接收就绪 + 线状态中断 */
    UART1_INTCfg(ENABLE, RB_IER_RECV_RDY | RB_IER_LINE_STAT);

    /* 使能 UART1 中断入口 */
    PFIC_EnableIRQ(UART1_IRQn);
}

/* ================== IRQ：UART1（按官方方式取flag） ==================
 *
 * 设计原则（非常重要）：
 *  - ISR 里只做“清标志 + 快速搬运”
 *  - 不做 printf、不做协议解析、不做复杂逻辑
 *  - 避免 ISR 时间过长导致丢字节或影响系统实时性
 *
 * 中断来源：
 *  - UART_II_LINE_STAT：线状态（溢出/帧错等），读状态寄存器清除
 *  - UART_II_RECV_RDY / UART_II_RECV_TOUT：接收就绪/超时，把 FIFO 里的字节全部搬到 ring
 */
__INTERRUPT
__HIGH_CODE
void UART1_IRQHandler(void)
{
    switch (UART1_GetITFlag())
    {
        case UART_II_LINE_STAT:
            /* 读线状态寄存器以清除错误标志 */
            (void)UART1_GetLinSTA();
            break;

        case UART_II_RECV_RDY:
        case UART_II_RECV_TOUT:
            /* FIFO 里有多少字节就搬多少字节到 ring */
            while (R8_UART1_RFC)
            {
                u1_rx_push(UART1_RecvByte());
            }
            break;

        default:
            /* 其他中断源：忽略 */
            break;
    }
}
