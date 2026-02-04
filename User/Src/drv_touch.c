#include "../Inc/drv_touch.h"

#include "../Inc/app_cfg.h"
#include "../Inc/bsp_time.h"
#include "../Inc/bsp_uart0.h"
#include "../Inc/bsp_uart1.h"
#include "../Inc/drv_dwin.h"  // DWIN_BuildTouchCtl / DWIN_BuildReadB0
#include "../Inc/drv_pwm.h"   // （可选：如果你未来想锁屏时关PWM）
#include <stdint.h>

/* =====================================================================
 * drv_touch.c 作用/定位：
 * ---------------------------------------------------------------------
 * DWIN/T5L “触控使能控制(0x00B0)” 的驱动层，用于实现“锁屏/解锁”：
 *
 *  - 锁屏：对 0..18 号控件逐条发送 “关闭触控(enable=0x0000)”
 *  - 解锁：对 0..18 号控件逐条发送 “开启触控(enable=0x0001)”
 *
 * 为什么要读回 0x00B0？
 *  - DWIN 的触控控件控制命令写入后，实际生效/内部状态可能不是瞬时更新
 *  - 通过读 0x00B0 返回值，确认该条控件的 enable 是否真的清零(=0x0000)
 *  - 若未清零，则等待再读一次，增强可靠性（抗屏幕忙/串口抖动）
 *
 * 设计原则：
 *  - 全流程非阻塞：UART1 发送采用“分段推进”，绝不等待 FIFO 空
 *  - 状态机推进：在主循环周期性调用 Touch_Task()，逐步完成 19 条控件配置
 *  - 有超时与重读：等待读回最多 50ms，若无回包则 20ms 后再读
 *
 * 依赖：
 *  - g_ms：全局 1ms tick（来自 bsp_time）
 *  - UART1_SendBuf_NB_Progress：UART1 非阻塞发送推进函数（来自 bsp_uart1）
 *  - Touch_OnB0Readback：由 drv_dwin 的 RX 解析回调调用（见 DWIN_RX_FromRingAndApply）
 * =====================================================================*/

/* ================== 非阻塞发送上下文 ==================
 *
 * 由于 Touch 命令有 14 字节（写）或 7 字节（读），而 UART FIFO 可能瞬时满，
 * 所以不能用“阻塞发送”方式（会拖慢主循环，影响屏幕输入响应）。
 *
 * 这里用一个简易 NB TX 上下文：
 *  - pending=1 表示还有数据没发完
 *  - sent 表示已发送的字节数
 *  - 每次 Touch_Task() 都调用 Touch_TxPump() 推进一小段
 */
typedef struct
{
    uint8_t pending;  // 1=正在发送中 0=空闲
    uint8_t buf[16];  // 待发送缓存（14/7 字节都放得下）
    uint8_t len;      // 本次帧长度
    uint8_t sent;     // 已发送字节数（0..len）
} nb_tx_t;

static nb_tx_t g_touch_tx = {0};

/*********************************************************************
 * @fn      Touch_TxStart
 *
 * @brief   启动一帧非阻塞发送（如果 TX 正忙则直接忽略）
 *
 * @details
 *  - 只在 g_touch_tx.pending==0 时允许启动，避免覆盖上一包未发完的数据
 *  - 启动后立刻推进一次（能发多少发多少），剩余字节由 Touch_TxPump() 推进
 *
 * @param   buf - 要发送的帧内容
 * @param   len - 帧长度（<=16）
 * @return  none
 *********************************************************************/
static void Touch_TxStart (const uint8_t *buf, uint8_t len)
{
    // 如果还在发上一包，就别覆盖
    if (g_touch_tx.pending)
        return;

    g_touch_tx.pending = 1;
    g_touch_tx.len = len;
    g_touch_tx.sent = 0;

    /* 拷贝到内部缓存：确保外部 buf 是栈变量也没问题 */
    for (uint8_t i = 0; i < len; i++) g_touch_tx.buf[i] = buf[i];

    /* 立刻推进一次：减少等待，提高“响应速度” */
    g_touch_tx.sent = UART1_SendBuf_NB_Progress ((const uint8_t *)g_touch_tx.buf,
                                                 g_touch_tx.len,
                                                 g_touch_tx.sent);
    if (g_touch_tx.sent >= g_touch_tx.len)
    {
        g_touch_tx.pending = 0;
        g_touch_tx.sent = 0;
    }
}

/*********************************************************************
 * @fn      Touch_TxPump
 *
 * @brief   推进当前非阻塞发送（若未发完则继续发）
 *
 * @details
 *  - 每次调用尝试向 UART1 FIFO 塞尽可能多的字节
 *  - FIFO 满则下次主循环再继续，不会阻塞
 *
 * @param   none
 * @return  none
 *********************************************************************/
static void Touch_TxPump (void)
{
    if (!g_touch_tx.pending)
        return;

    g_touch_tx.sent = UART1_SendBuf_NB_Progress ((const uint8_t *)g_touch_tx.buf,
                                                 g_touch_tx.len,
                                                 g_touch_tx.sent);
    if (g_touch_tx.sent >= g_touch_tx.len)
    {
        g_touch_tx.pending = 0;
        g_touch_tx.sent = 0;
    }
}

/* ================== Touch 状态机定义 ==================
 *
 * 状态说明：
 *  - TOUCH_SEND_WRITE  ：发送写 0x00B0（对当前控件 order 写 enable）
 *  - TOUCH_WAIT_20MS_1 ：写完等 20ms（给屏幕内部处理时间）
 *  - TOUCH_SEND_READB0 ：发送读 0x00B0（读取当前状态）
 *  - TOUCH_WAIT_B0     ：等待读回包（或超时）
 *  - TOUCH_WAIT_20MS_2 ：如果未清零/或超时，等 20ms 再读一次
 */
typedef enum
{
    TOUCH_IDLE = 0,
    TOUCH_SEND_WRITE,   // 发 0x00B0 写(关/开)
    TOUCH_WAIT_20MS_1,  // 等20ms
    TOUCH_SEND_READB0,  // 发读0xB0
    TOUCH_WAIT_B0,      // 等回包（或超时后再等20ms重读）
    TOUCH_WAIT_20MS_2,  // 如果没清零，等20ms再读一次
} touch_state_t;

/* ================== 状态机运行时变量 ================== */
static volatile touch_state_t g_touch_st = TOUCH_IDLE;
static volatile uint8_t g_touch_lock_target = 0;  // 1=要锁 0=要解锁
static volatile uint8_t g_touch_idx = 0;          // 当前处理的顺序号 0..18
static volatile uint32_t g_touch_t0 = 0;          // 当前状态起始时间戳（ms）

/* ================== 0x00B0 读回结果缓存 ==================
 *
 * 由 drv_dwin 的 RX 解析识别到 addr==0x00B0 的 0x83 回包后，
 * 调用 Touch_OnB0Readback(val)，写入 g_b0_val 并置 g_b0_updated=1。
 */
static volatile uint8_t g_b0_updated = 0;  // 1=收到新的读回值
static volatile uint16_t g_b0_val = 0;     // 读回的数据（一般期待 0x0000/0x0001）

/*********************************************************************
 * @fn      Touch_KeycodeByOrder
 *
 * @brief   根据控件 order 选择 keycode
 *
 * @details
 * 你当前逻辑：
 *  - order <= 5 ：认为是“增量调节”控件，keycode=0x02
 *  - order >  5 ：认为是“变量录入”控件，keycode=0x00
 *
 * 注：这是你屏幕工程里对控件类型的约定/经验值，
 *     未来若控件类型调整，应同步改这里。
 *
 * @param   order - 控件顺序号（0..18）
 * @return  keycode
 *********************************************************************/
static uint8_t Touch_KeycodeByOrder (uint8_t order)
{
    if (order <= 5)
        return 0x02;  // 增量调节
    else
        return 0x00;  // 变量录入
}

/*********************************************************************
 * @fn      Touch_OnB0Readback
 *
 * @brief   由 DWIN RX 解析层回调：上报 0x00B0 的读回值
 *
 * @details
 *  - Touch_Task() 在 TOUCH_WAIT_B0 状态中轮询 g_b0_updated
 *  - 一旦置位，说明收到了本次读命令对应的返回值
 *
 * @param   val - 从屏幕读回的 0x00B0 数据
 * @return  none
 *********************************************************************/
void Touch_OnB0Readback (uint16_t val)
{
    g_b0_val = val;
    g_b0_updated = 1;
}

/*********************************************************************
 * @fn      Touch_RequestLock
 *
 * @brief   发起一次锁屏/解锁请求（异步执行，靠 Touch_Task() 逐步完成）
 *
 * @details
 *  - lock1=1：锁屏（把 0..18 控件的 enable 写为 0x0000）
 *  - lock1=0：解锁（把 0..18 控件的 enable 写为 0x0001）
 *  - 这里不会立刻完成，而是把状态机切到 TOUCH_SEND_WRITE 开始跑流程
 *
 * 注意：
 *  - 若你在“正在锁/解锁中”再次调用，会直接覆盖目标并从 idx=0 重新开始
 *    （符合多数“以最后一次请求为准”的业务预期）
 *
 * @param   lock1 - 1=锁屏 0=解锁
 * @return  none
 *********************************************************************/
void Touch_RequestLock (uint8_t lock1)
{
    g_touch_lock_target = lock1 ? 1 : 0;
    g_touch_idx = 0;
    g_b0_updated = 0;
    g_touch_st = TOUCH_SEND_WRITE;
}

/*********************************************************************
 * @fn      Touch_Task
 *
 * @brief   触控锁屏/解锁状态机任务（主循环周期性调用）
 *
 * @details
 * 状态机流程（对每个 order=0..18）：
 *  1) 发送写 0x00B0（enable=0x0000 或 0x0001）
 *  2) 等 20ms
 *  3) 发送读 0x00B0
 *  4) 等待回包：若 50ms 未回，等 20ms 再读一次
 *  5) 若回包 val==0x0000（锁屏场景期待清零），则进入下一个 order
 *     否则等待 20ms 再读一次，直到清零
 *
 * 说明：
 *  - 你现在只检查 “val==0x0000” 作为成功条件，
 *    更偏向“锁屏必须清零成功”的可靠性策略。
 *  - 解锁时 enable=0x0001，但这里依然用 val==0x0000 的判断逻辑；
 *    这是你原始代码的行为：它更像是在“确保 0xB0 清零完成”这一特定语义下工作。
 *    （如果未来要严格验证解锁=0x0001，需要在这里按 target 分支判断）
 *
 * @param   none
 * @return  none
 *********************************************************************/
void Touch_Task (void)
{
    /* 推进当前非阻塞发送：保证 TX FIFO 不堵塞 */
    Touch_TxPump();

    switch (g_touch_st)
    {
        default:
        case TOUCH_IDLE:
            break;

        case TOUCH_SEND_WRITE:
        {
            g_b0_updated = 0;  // 防旧包：清掉上一次读回标志

            /* 写命令之前必须保证 TX 空闲（否则会覆盖 tx 缓冲/打乱顺序） */
            if (g_touch_tx.pending)
                break;

            /* 所有控件处理完毕，回到空闲 */
            if (g_touch_idx > 18)
            {
                g_touch_st = TOUCH_IDLE;
                break;
            }

            /* 组帧：写 0x00B0 */
            uint8_t fr14[14];
            uint8_t key = Touch_KeycodeByOrder (g_touch_idx);

            /* 锁屏写 0x0000，解锁写 0x0001 */
            uint16_t en = g_touch_lock_target ? 0x0000 : 0x0001;

            DWIN_BuildTouchCtl (0x0000, g_touch_idx, key, en, fr14);
            Touch_TxStart (fr14, 14);

#if DEBUG_PRINT_TX_FRAME
            U0_PrintStr (g_touch_lock_target ? "[TOUCH_LOCK] " : "[TOUCH_UNLOCK] ");
            U0_PrintHexBuf (fr14, 14);
            U0_PrintStr ("\r\n");
#endif

            /* 进入写后等待 */
            g_touch_t0 = g_ms;
            g_touch_st = TOUCH_WAIT_20MS_1;
        }
        break;

        case TOUCH_WAIT_20MS_1:
            /* 给屏幕内部处理时间，避免写完立刻读导致读到旧状态 */
            if ((uint32_t)(g_ms - g_touch_t0) >= 20u)
            {
                g_touch_st = TOUCH_SEND_READB0;
            }
            break;

        case TOUCH_SEND_READB0:
        {
            /* 读命令之前也必须等 TX 空闲 */
            if (g_touch_tx.pending)
                break;

            uint8_t fr7[7];
            DWIN_BuildReadB0 (fr7);

            /* 发送读 0x00B0（7字节标准帧） */
            Touch_TxStart (fr7, 7);

#if DEBUG_PRINT_TX_FRAME
            U0_PrintStr ("[B0_RD] ");
            U0_PrintHexBuf (fr7, 7);
            U0_PrintStr ("\r\n");
#endif

            g_b0_updated = 0;
            g_touch_t0 = g_ms;
            g_touch_st = TOUCH_WAIT_B0;
        }
        break;

        case TOUCH_WAIT_B0:
        {
            /* 等回包；如果 50ms 都没回，就走“等20ms再读一次” */
            if (g_b0_updated)
            {
                /* 收到读回包 */
                g_b0_updated = 0;

                if (g_b0_val == 0x0000)
                {
                    /* 认为“清零成功”：进入下一控件 */
                    g_touch_idx++;
                    g_touch_st = TOUCH_SEND_WRITE;
                }
                else
                {
                    /* 未清零：延迟后重读，增强可靠性 */
                    g_touch_t0 = g_ms;
                    g_touch_st = TOUCH_WAIT_20MS_2;
                }
            }
            else
            {
                /* 未收到回包：超时后进入等待，再发起重读 */
                if ((uint32_t)(g_ms - g_touch_t0) >= 50u)
                {
                    g_touch_t0 = g_ms;
                    g_touch_st = TOUCH_WAIT_20MS_2;
                }
            }
        }
        break;

        case TOUCH_WAIT_20MS_2:
            /* 重读前等待一小段时间（给屏幕缓冲/忙状态恢复） */
            if ((uint32_t)(g_ms - g_touch_t0) >= 20u)
            {
                g_touch_st = TOUCH_SEND_READB0;
            }
            break;
    }
}
