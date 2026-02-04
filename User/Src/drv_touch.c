#include "../Inc/drv_touch.h"

#include "../Inc/app_cfg.h"
#include "../Inc/bsp_time.h"
#include "../Inc/bsp_uart0.h"
#include "../Inc/bsp_uart1.h"
#include "../Inc/drv_dwin.h"   // DWIN_BuildTouchCtl / DWIN_BuildReadB0
#include "../Inc/drv_pwm.h"    // （可选：如果你未来想锁屏时关PWM）
#include <stdint.h>

typedef struct
{
    uint8_t pending;
    uint8_t buf[16];
    uint8_t len;
    uint8_t sent;
} nb_tx_t;

static nb_tx_t g_touch_tx = {0};

static void Touch_TxStart(const uint8_t *buf, uint8_t len)
{
    // 如果还在发上一包，就别覆盖
    if (g_touch_tx.pending) return;

    g_touch_tx.pending = 1;
    g_touch_tx.len = len;
    g_touch_tx.sent = 0;
    for (uint8_t i = 0; i < len; i++) g_touch_tx.buf[i] = buf[i];

    // 立刻推进一次
    g_touch_tx.sent = UART1_SendBuf_NB_Progress((const uint8_t *)g_touch_tx.buf, g_touch_tx.len, g_touch_tx.sent);
    if (g_touch_tx.sent >= g_touch_tx.len)
    {
        g_touch_tx.pending = 0;
        g_touch_tx.sent = 0;
    }
}

static void Touch_TxPump(void)
{
    if (!g_touch_tx.pending) return;

    g_touch_tx.sent = UART1_SendBuf_NB_Progress((const uint8_t *)g_touch_tx.buf, g_touch_tx.len, g_touch_tx.sent);
    if (g_touch_tx.sent >= g_touch_tx.len)
    {
        g_touch_tx.pending = 0;
        g_touch_tx.sent = 0;
    }
}

typedef enum
{
    TOUCH_IDLE = 0,
    TOUCH_SEND_WRITE,   // 发 0x00B0 写(关/开)
    TOUCH_WAIT_20MS_1,  // 等20ms
    TOUCH_SEND_READB0,  // 发读0xB0
    TOUCH_WAIT_B0,      // 等回包（或超时后再等20ms重读）
    TOUCH_WAIT_20MS_2,  // 如果没清零，等20ms再读一次
} touch_state_t;

static volatile touch_state_t g_touch_st = TOUCH_IDLE;
static volatile uint8_t g_touch_lock_target = 0;  // 1=要锁 0=要解锁
static volatile uint8_t g_touch_idx = 0;          // 当前处理的顺序号 0..18
static volatile uint32_t g_touch_t0 = 0;

static volatile uint8_t g_b0_updated = 0;
static volatile uint16_t g_b0_val = 0;

static uint8_t Touch_KeycodeByOrder(uint8_t order)
{
    if (order <= 5)
        return 0x02;  // 增量调节
    else
        return 0x00;  // 变量录入
}

/* 由 RX 解析调用：拿到 0xB0 返回值 */
void Touch_OnB0Readback(uint16_t val)
{
    g_b0_val = val;
    g_b0_updated = 1;
}

void Touch_RequestLock(uint8_t lock1)
{
    g_touch_lock_target = lock1 ? 1 : 0;
    g_touch_idx = 0;
    g_b0_updated = 0;
    g_touch_st = TOUCH_SEND_WRITE;
}

void Touch_Task(void)
{
    // 推进当前非阻塞发送
    Touch_TxPump();

    switch (g_touch_st)
    {
        default:
        case TOUCH_IDLE:
            break;

        case TOUCH_SEND_WRITE:
        {
            g_b0_updated = 0;  // 防旧包
            // 发送写之前，必须确保 TX 空闲
            if (g_touch_tx.pending) break;

            if (g_touch_idx > 18)
            {
                g_touch_st = TOUCH_IDLE;
                break;
            }

            uint8_t fr14[14];
            uint8_t key = Touch_KeycodeByOrder(g_touch_idx);
            uint16_t en = g_touch_lock_target ? 0x0000 : 0x0001;

            DWIN_BuildTouchCtl(0x0000, g_touch_idx, key, en, fr14);
            Touch_TxStart(fr14, 14);

#if DEBUG_PRINT_TX_FRAME
            U0_PrintStr(g_touch_lock_target ? "[TOUCH_LOCK] " : "[TOUCH_UNLOCK] ");
            U0_PrintHexBuf(fr14, 14);
            U0_PrintStr("\r\n");
#endif

            g_touch_t0 = g_ms;
            g_touch_st = TOUCH_WAIT_20MS_1;
        }
        break;

        case TOUCH_WAIT_20MS_1:
            if ((uint32_t)(g_ms - g_touch_t0) >= 20u)
            {
                g_touch_st = TOUCH_SEND_READB0;
            }
            break;

        case TOUCH_SEND_READB0:
        {
            if (g_touch_tx.pending) break;

            uint8_t fr7[7];
            DWIN_BuildReadB0(fr7);
            Touch_TxStart(fr7, 7);  // 更标准：7字节（按你手册）

#if DEBUG_PRINT_TX_FRAME
            U0_PrintStr("[B0_RD] ");
            U0_PrintHexBuf(fr7, 7);
            U0_PrintStr("\r\n");
#endif

            g_b0_updated = 0;
            g_touch_t0 = g_ms;
            g_touch_st = TOUCH_WAIT_B0;
        }
        break;

        case TOUCH_WAIT_B0:
        {
            // 等回包；如果 50ms 都没回，就走“等20ms再读一次”
            if (g_b0_updated)
            {
                g_b0_updated = 0;

                if (g_b0_val == 0x0000)
                {
                    // 清零了：进入下一条
                    g_touch_idx++;
                    g_touch_st = TOUCH_SEND_WRITE;
                }
                else
                {
                    // 未清零：等20ms再读
                    g_touch_t0 = g_ms;
                    g_touch_st = TOUCH_WAIT_20MS_2;
                }
            }
            else
            {
                if ((uint32_t)(g_ms - g_touch_t0) >= 50u)
                {
                    g_touch_t0 = g_ms;
                    g_touch_st = TOUCH_WAIT_20MS_2;
                }
            }
        }
        break;

        case TOUCH_WAIT_20MS_2:
            if ((uint32_t)(g_ms - g_touch_t0) >= 20u)
            {
                g_touch_st = TOUCH_SEND_READB0;
            }
            break;
    }
}
