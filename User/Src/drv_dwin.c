#include "../Inc/drv_dwin.h"

#include "CH59x_common.h"
#include "../Inc/app_cfg.h"
#include "../Inc/app_util.h"

#include "../Inc/bsp_time.h"
#include "../Inc/bsp_uart0.h"
#include "../Inc/bsp_uart1.h"

#include "../Inc/drv_pwm.h"
#include "../Inc/drv_switch.h"
#include "../Inc/drv_touch.h"

#include <string.h>
#include <stdio.h>

/* ================== lock ================== */
static volatile uint8_t g_lock_sw = 0;  // 0=不锁屏 1=锁屏

/* ================== DWIN 局部回写（限频 + 非阻塞） ================== */
static volatile uint8_t g_dwin_need_flush = 0;
static volatile uint16_t g_dwin_flush_vp = 0;
static volatile uint16_t g_dwin_flush_val = 0;

static volatile uint8_t g_dwin_flush_pending = 0;  // 发送未完成，下次继续
static volatile uint8_t g_dwin_flush_buf[8];
static volatile uint8_t g_dwin_flush_sent = 0;  // 已发送字节数

static uint32_t g_last_flush_ms = 0;

/* ================== DWIN 写帧构建 / 回写推进 ================== */
static void DWIN_BuildWrite16(uint16_t addr, uint16_t value, uint8_t out8[8])
{
    out8[0] = 0x5A;
    out8[1] = 0xA5;
    out8[2] = 0x05;
    out8[3] = 0x82;
    out8[4] = (uint8_t)(addr >> 8);
    out8[5] = (uint8_t)(addr & 0xFF);
    out8[6] = (uint8_t)(value >> 8);
    out8[7] = (uint8_t)(value & 0xFF);
}

static void DWIN_MarkFlush(uint16_t vp, uint16_t val)
{
    g_dwin_flush_vp = vp;
    g_dwin_flush_val = val;
    g_dwin_need_flush = 1;
}

/* 非阻塞 flush：FIFO 满就下次继续，不影响“响应屏幕输入” */
void DWIN_FlushIfNeeded(void)
{
    /* 若正在发送上一次 flush，先推进发送 */
    if (g_dwin_flush_pending)
    {
        g_dwin_flush_sent = UART1_SendBuf_NB_Progress((const uint8_t *)g_dwin_flush_buf, 8, g_dwin_flush_sent);
        if (g_dwin_flush_sent >= 8)
        {
            g_dwin_flush_pending = 0;
            g_dwin_flush_sent = 0;
        }
        return;
    }

    if (!g_dwin_need_flush) return;
    if ((uint32_t)(g_ms - g_last_flush_ms) < DWIN_FLUSH_MIN_INTERVAL_MS) return;

    g_dwin_need_flush = 0;
    g_last_flush_ms = g_ms;

    uint8_t tmp[8];
    DWIN_BuildWrite16(g_dwin_flush_vp, g_dwin_flush_val, tmp);

#if DEBUG_PRINT_TX_FRAME
    U0_PrintStr("[TXF] ");
    U0_PrintHexBuf(tmp, 8);
    U0_PrintStr("\r\n");
#endif

    for (uint8_t i = 0; i < 8; i++) g_dwin_flush_buf[i] = tmp[i];
    g_dwin_flush_sent = 0;
    g_dwin_flush_pending = 1;

    /* 立刻尝试推进一次 */
    g_dwin_flush_sent = UART1_SendBuf_NB_Progress((const uint8_t *)g_dwin_flush_buf, 8, g_dwin_flush_sent);
    if (g_dwin_flush_sent >= 8)
    {
        g_dwin_flush_pending = 0;
        g_dwin_flush_sent = 0;
    }
}

/* ================== Touch 协议构建（保持原样） ================== */
#define DWIN_ADDR_TOUCH_CTL 0x00B0

/* 14字节：5A A5 0B 82 00 B0  5A A5  00 00  order  key  00 00/00 01 */
void DWIN_BuildTouchCtl(uint16_t page, uint8_t order, uint8_t keycode, uint16_t enable01, uint8_t out14[14])
{
    out14[0] = 0x5A;
    out14[1] = 0xA5;
    out14[2] = 0x0B;  // payload=11
    out14[3] = 0x82;  // write
    out14[4] = 0x00;
    out14[5] = 0xB0;

    out14[6] = 0x5A;  // start token
    out14[7] = 0xA5;

    out14[8] = (uint8_t)(page >> 8);
    out14[9] = (uint8_t)(page & 0xFF);

    out14[10] = order;                     // 顺序号
    out14[11] = keycode;                   // 功能键码
    out14[12] = (uint8_t)(enable01 >> 8);  // 0000=关 0001=开
    out14[13] = (uint8_t)(enable01 & 0xFF);
}

/* 7字节：5A A5 04 83 00 B0 01 */
void DWIN_BuildReadB0(uint8_t out7[7])
{
    out7[0] = 0x5A;
    out7[1] = 0xA5;
    out7[2] = 0x04;
    out7[3] = 0x83;
    out7[4] = 0x00;
    out7[5] = 0xB0;
    out7[6] = 0x01;
    // 有的资料是 7字节，你这套解析按 8字节发更稳（不影响T5L）
}

/* ================== VP 映射表（无 switch） ================== */
typedef enum
{
    VP_U8 = 0,
    VP_U16 = 1
} vp_type_t;

typedef void (*vp_cb_t)(uint16_t vp);

typedef struct
{
    uint16_t vp;
    vp_type_t type;
    void *ptr;
    uint16_t minv;
    uint16_t maxv;
    vp_cb_t on_change;
} vp_map_t;

static void OnFreqChanged(uint16_t vp)
{
    (void)vp;
    PWM_SetFreq_kHz(pwm_freq_khz);
    g_pwm_dirty = 1;
}

static void OnRampChanged(uint16_t vp)
{
    (void)vp;
    g_ramp_enable = (g_ramp_enable ? 1 : 0);
    g_ramp_elapsed_ms = 0;
    g_pwm_dirty = 1;
}

static void OnParamChanged(uint16_t vp)
{
    (void)vp;
    g_pwm_dirty = 1;
}

static void OnLaserChanged(uint16_t vp)
{
    (void)vp;
    /* 开关切换后立刻应用到输出 */
    g_pwm_dirty = 1;
}

static void OnSwitchChanged(uint16_t vp)
{
    (void)vp;
    Apply_SwitchPins_AndPrint();
}

static void OnLockChanged(uint16_t vp)
{
    (void)vp;

    // g_lock_sw 已被 VP_ApplyWrite 写入了（0/1）
    Touch_RequestLock(g_lock_sw);

    // 如果你希望锁屏一瞬间立刻把PWM关了，也可以加：g_pwm_dirty=1;
}

static vp_map_t g_vp_map[] = {
    {VP_PWM_FREQ,    VP_U16, &pwm_freq_khz,          1, 50,   OnFreqChanged  },

    {VP_CH1_DEFAULT, VP_U8,  &pwm[0].duty_default,   0, 100,  OnParamChanged },
    {VP_CH2_DEFAULT, VP_U8,  &pwm[1].duty_default,   0, 100,  OnParamChanged },
    {VP_CH3_DEFAULT, VP_U8,  &pwm[2].duty_default,   0, 100,  OnParamChanged },

    {VP_CH1_START,   VP_U8,  &pwm[0].duty_start,     0, 100,  OnParamChanged },
    {VP_CH2_START,   VP_U8,  &pwm[1].duty_start,     0, 100,  OnParamChanged },
    {VP_CH3_START,   VP_U8,  &pwm[2].duty_start,     0, 100,  OnParamChanged },

    {VP_CH1_END,     VP_U8,  &pwm[0].duty_end,       0, 100,  OnParamChanged },
    {VP_CH2_END,     VP_U8,  &pwm[1].duty_end,       0, 100,  OnParamChanged },
    {VP_CH3_END,     VP_U8,  &pwm[2].duty_end,       0, 100,  OnParamChanged },

    {VP_CH1_TIME,    VP_U16, &pwm[0].ramp_time_s,    0, 9999, OnParamChanged },
    {VP_CH2_TIME,    VP_U16, &pwm[1].ramp_time_s,    0, 9999, OnParamChanged },
    {VP_CH3_TIME,    VP_U16, &pwm[2].ramp_time_s,    0, 9999, OnParamChanged },

    {VP_RAMP_ENABLE, VP_U8,  (void *)&g_ramp_enable, 0, 1,    OnRampChanged  },

    /* 三个激光开关（0/1） */
    {VP_LASER1_SW,   VP_U8,  (void *)&g_laser_en[0], 0, 1,    OnLaserChanged },

    {VP_LASER2_SW,   VP_U8,  (void *)&g_laser_en[1], 0, 1,    OnLaserChanged },
    {VP_LASER3_SW,   VP_U8,  (void *)&g_laser_en[2], 0, 1,    OnLaserChanged },

    /* PA11/PA15 开关 */
    {VP_LASERPWR_SW, VP_U8,  (void *)&g_laserpwr_sw, 0, 1,    OnSwitchChanged},
    {VP_REDLIGHT_SW, VP_U8,  (void *)&g_redlight_sw, 0, 1,    OnSwitchChanged},
    {VP_LOCK_SW,     VP_U8,  (void *)&g_lock_sw,     0, 1,    OnLockChanged  },
};

static uint8_t VP_ApplyWrite(uint16_t vp, uint16_t val, uint8_t cmd)
{
    const uint16_t n = (uint16_t)(sizeof(g_vp_map) / sizeof(g_vp_map[0]));
    for (uint16_t i = 0; i < n; i++)
    {
        if (g_vp_map[i].vp != vp) continue;

        uint16_t v = clamp_u16(val, g_vp_map[i].minv, g_vp_map[i].maxv);

        if (g_vp_map[i].type == VP_U8)
            *(uint8_t *)g_vp_map[i].ptr = (uint8_t)v;
        else
            *(uint16_t *)g_vp_map[i].ptr = v;

        /* ?只有屏幕写入(0x82)才回写 clamp 值，避免 0x83 上报震荡 */
        if (cmd == 0x82)
        {
            if (g_vp_map[i].type == VP_U8)
                DWIN_MarkFlush(vp, *(uint8_t *)g_vp_map[i].ptr);
            else
                DWIN_MarkFlush(vp, *(uint16_t *)g_vp_map[i].ptr);
        }

        if (g_vp_map[i].on_change) g_vp_map[i].on_change(vp);
        return 1;
    }
    return 0;
}

/* ================== DWIN RX：从 ring 取字节，稳健按帧解析 ==================
 * 帧：5A A5 LEN + LEN字节payload，总长=3+LEN
 */
void DWIN_RX_FromRingAndApply(void)
{
    enum
    {
        S_WAIT_5A = 0,
        S_WAIT_A5,
        S_WAIT_LEN,
        S_WAIT_PAYLOAD
    };

    static uint8_t state = S_WAIT_5A;

    static uint8_t buf[64];
    static uint16_t idx = 0;
    static uint16_t frame_len = 0;
    static uint8_t len = 0;

#if DEBUG_PRINT_RX_FRAME && (DEBUG_FRAME_MIN_INTERVAL_MS > 0)
    static uint32_t last_print_ms = 0;
#endif

    uint8_t b;
    while (u1_rx_pop(&b))
    {
        switch (state)
        {
            case S_WAIT_5A:
                if (b == 0x5A)
                {
                    buf[0] = b;
                    idx = 1;
                    state = S_WAIT_A5;
                }
                break;

            case S_WAIT_A5:
                if (b == 0xA5)
                {
                    buf[idx++] = b;
                    state = S_WAIT_LEN;
                }
                else if (b == 0x5A)
                {
                    buf[0] = 0x5A;
                    idx = 1;
                    state = S_WAIT_A5;
                }
                else
                {
                    state = S_WAIT_5A;
                }
                break;

            case S_WAIT_LEN:
                len = b;
                frame_len = (uint16_t)(3u + (uint16_t)len);
                if (frame_len > sizeof(buf) || len == 0)
                {
                    state = S_WAIT_5A;
                    idx = 0;
                    break;
                }
                buf[idx++] = b;
                state = S_WAIT_PAYLOAD;
                break;

            case S_WAIT_PAYLOAD:
                buf[idx++] = b;
                if (idx >= frame_len)
                {
#if DEBUG_PRINT_RX_FRAME
#if (DEBUG_FRAME_MIN_INTERVAL_MS > 0)
                    if ((uint32_t)(g_ms - last_print_ms) >= DEBUG_FRAME_MIN_INTERVAL_MS)
                    {
                        last_print_ms = g_ms;
                        U0_PrintStr("[RXF] ");
                        U0_PrintHexBuf(buf, frame_len);
                        U0_PrintStr("\r\n");
                    }
#else
                    U0_PrintStr("[RXF] ");
                    U0_PrintHexBuf(buf, frame_len);
                    U0_PrintStr("\r\n");
#endif
#endif

                    uint8_t cmd = buf[3];
                    /* ===== 新增：打印 OK 帧 ===== */
                    if (cmd == 0x82 && len == 0x03)
                    {
                        /* 5A A5 03 82 4F 4B */
                        if (buf[4] == 0x4F && buf[5] == 0x4B)
                        {
                            U0_PrintStr("[DWIN_OK] OK\r\n");
                        }
                        else
                        {
                            U0_PrintStr("[DWIN_82_LEN3] ");
                            U0_PrintHexBuf(buf, frame_len);
                            U0_PrintStr("\r\n");
                        }
                    }
                    else if ((cmd == 0x82 || cmd == 0x83) && (len == 0x05 || len == 0x06))
                    {
                        uint16_t addr = ((uint16_t)buf[4] << 8) | buf[5];
                        uint16_t val = 0;

                        if (len == 0x05)
                        {
                            val = ((uint16_t)buf[6] << 8) | buf[7];
                        }
                        else /* len == 0x06 */
                        {
                            val = ((uint16_t)buf[7] << 8) | buf[8];
                        }

                        /* 先截获 0x00B0 的清零返回 */
                        if (cmd == 0x83 && len == 0x06 && addr == 0x00B0)
                        {
                            // buf[6] 是数量=0x01，buf[7..8] 是数据
                            Touch_OnB0Readback(val);
                        }
                        else
                        {
                            (void)VP_ApplyWrite(addr, val, cmd);
                        }
                    }

                    state = S_WAIT_5A;
                    idx = 0;
                    frame_len = 0;
                    len = 0;
                }
                break;

            default:
                state = S_WAIT_5A;
                idx = 0;
                break;
        }
    }
}

/* ================== UART1 发送8字节帧 + UART0 镜像打印（可开关/可限频） ================== */
#define LOG_UART1_TX_FRAME 1    // 1=打印 0=不打印
#define LOG_UART1_TX_MIN_MS 0u  // 0=不限频；例如 50u 表示 50ms 最多打印一次

static void UART1_SendFrame8_WithLog(char *tag, uint8_t fr[8])
{
    /* 真正发送给屏幕 */
    UART1_SendString(fr, 8);
#if LOG_UART1_TX_FRAME
#if (LOG_UART1_TX_MIN_MS > 0)
    static uint32_t last_ms = 0;
    if ((uint32_t)(g_ms - last_ms) >= LOG_UART1_TX_MIN_MS)
    {
        last_ms = g_ms;
        U0_PrintStr(tag);
        U0_PrintStr(" ");
        U0_PrintHexBuf(fr, 8);
        U0_PrintStr("\r\n");
    }
#else
    U0_PrintStr(tag);
    U0_PrintStr(" ");
    U0_PrintHexBuf(fr, 8);
    U0_PrintStr("\r\n");
#endif
#endif
}

static void DWIN_UpdateOneVP_Blocking(uint16_t vp, uint16_t val)
{
    uint8_t fr[8];
    DWIN_BuildWrite16(vp, val, fr);
    UART1_SendString(fr, 8);
    UART0_SendString(fr, 8);
}

void DWIN_RefreshAll_ALL_U0U1(void)
{
    // 一次性把关键VP都刷一遍：UART1给屏幕，UART0镜像打印/抓包
    DWIN_UpdateOneVP_Blocking(VP_PWM_FREQ, pwm_freq_khz);

    DWIN_UpdateOneVP_Blocking(VP_CH1_DEFAULT, pwm[0].duty_default);
    DWIN_UpdateOneVP_Blocking(VP_CH2_DEFAULT, pwm[1].duty_default);
    DWIN_UpdateOneVP_Blocking(VP_CH3_DEFAULT, pwm[2].duty_default);

    DWIN_UpdateOneVP_Blocking(VP_CH1_START, pwm[0].duty_start);
    DWIN_UpdateOneVP_Blocking(VP_CH2_START, pwm[1].duty_start);
    DWIN_UpdateOneVP_Blocking(VP_CH3_START, pwm[2].duty_start);

    DWIN_UpdateOneVP_Blocking(VP_CH1_END, pwm[0].duty_end);
    DWIN_UpdateOneVP_Blocking(VP_CH2_END, pwm[1].duty_end);
    DWIN_UpdateOneVP_Blocking(VP_CH3_END, pwm[2].duty_end);

    DWIN_UpdateOneVP_Blocking(VP_CH1_TIME, pwm[0].ramp_time_s);
    DWIN_UpdateOneVP_Blocking(VP_CH2_TIME, pwm[1].ramp_time_s);
    DWIN_UpdateOneVP_Blocking(VP_CH3_TIME, pwm[2].ramp_time_s);

    DWIN_UpdateOneVP_Blocking(VP_RAMP_ENABLE, g_ramp_enable);

    DWIN_UpdateOneVP_Blocking(VP_LASER1_SW, g_laser_en[0]);
    DWIN_UpdateOneVP_Blocking(VP_LASER2_SW, g_laser_en[1]);
    DWIN_UpdateOneVP_Blocking(VP_LASER3_SW, g_laser_en[2]);

    DWIN_UpdateOneVP_Blocking(VP_LASERPWR_SW, g_laserpwr_sw);
    DWIN_UpdateOneVP_Blocking(VP_REDLIGHT_SW, g_redlight_sw);
    DWIN_UpdateOneVP_Blocking(VP_LOCK_SW, g_lock_sw);
}
