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

/* =====================================================================
 * drv_dwin.c 作用/定位：
 * ---------------------------------------------------------------------
 * 这是 DWIN 屏幕通信协议层（UART1）：
 *  1) RX：从 UART1 ring 取字节，按 5A A5 LEN 帧格式解析
 *  2) VP 写入：把屏幕写入的 VP(addr,val) 映射到系统参数（PWM/开关/锁屏等）
 *  3) clamp 回写：对超范围输入做 clamp，并“限频+非阻塞”回写到屏幕
 *  4) Touch 控制帧构建：提供 0x00B0 相关帧构建函数给 drv_touch 使用
 *
 * 设计原则：
 *  - ISR 只搬运字节到 ring（在 bsp_uart1 中完成）
 *  - 本模块只在主循环中解析/处理，不使用 delay，不阻塞关键路径
 *  - 发送回写采用 NB（non-blocking）推进发送，避免影响 RX 的实时性
 * =====================================================================*/

/* ================== lock ==================
 * 锁屏开关（来自 VP_LOCK_SW）
 *  - 0：不锁屏（解锁）
 *  - 1：锁屏
 *
 * 注意：锁屏动作实际由 drv_touch 的 Touch_RequestLock() 驱动，
 *      此处仅保存 VP 写入值，并触发回调发起锁/解锁流程。
 */
static volatile uint8_t g_lock_sw = 0;  // 0=不锁屏 1=锁屏

/* ================== DWIN 局部回写（限频 + 非阻塞） ==================
 *
 * DWIN_MarkFlush(vp,val) 会“挂起一次回写请求”，DWIN_FlushIfNeeded()
 * 在主循环中被调用，它会：
 *  - 若 TX FIFO 防止阻塞：采用 UART1_SendBuf_NB_Progress 逐步发送 8 字节写帧
 *  - 限频：最小间隔 DWIN_FLUSH_MIN_INTERVAL_MS，避免写爆屏幕或造成抖动
 *
 * 重要语义：
 *  - 这里是“单槽”flush（只保留最后一次 vp/val），后来的覆盖前面的
 *  - 这是刻意设计：clamp 回写属于“最终值”，不需要每一次都回写
 */
static volatile uint8_t  g_dwin_need_flush = 0;
static volatile uint16_t g_dwin_flush_vp   = 0;
static volatile uint16_t g_dwin_flush_val  = 0;

static volatile uint8_t  g_dwin_flush_pending = 0;  // 发送未完成，下次继续
static volatile uint8_t  g_dwin_flush_buf[8];       // 本次要发送的 8 字节写帧缓存
static volatile uint8_t  g_dwin_flush_sent = 0;     // 已发送字节数（0..8）

static uint32_t g_last_flush_ms = 0;  // 上次 flush 实际开始发送的时间戳（用于限频）

/* ================== DWIN 写帧构建 / 回写推进 ==================
 *
 * DWIN 写 VP（16-bit）帧格式（8字节）：
 *   5A A5 05 82  AA BB  CC DD
 *     - 05: payload len = 5
 *     - 82: write VP
 *     - AA BB: VP addr (big-endian)
 *     - CC DD: value   (big-endian)
 */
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

/* 将“需要回写”的 VP 和值挂起（单槽覆盖式）
 * 典型触发点：
 *  - VP_ApplyWrite() 里对屏幕写入值 clamp 后，回写 clamp 值
 */
static void DWIN_MarkFlush(uint16_t vp, uint16_t val)
{
    g_dwin_flush_vp  = vp;
    g_dwin_flush_val = val;
    g_dwin_need_flush = 1;
}

/*********************************************************************
 * @fn      DWIN_FlushIfNeeded
 *
 * @brief   执行一次“非阻塞 + 限频”的 VP 回写推进
 *
 * @details
 *  - 若上一次 flush 的 8 字节还没发完：继续推进发送
 *  - 若没有待回写：直接返回
 *  - 若未到限频间隔：直接返回
 *  - 若可以发送：构建 8 字节写帧并开始 NB 发送
 *
 * 设计要点：
 *  - 永远不阻塞（FIFO 满就下次继续），保证“RX 解析优先级”
 *  - flush 只做“clamp 回写”，避免屏幕写入->上报->回写->再上报的震荡
 *
 * @param   none
 * @return  none
 *********************************************************************/
void DWIN_FlushIfNeeded(void)
{
    /* 若正在发送上一次 flush，先推进发送 */
    if (g_dwin_flush_pending)
    {
        g_dwin_flush_sent =
            UART1_SendBuf_NB_Progress((const uint8_t *)g_dwin_flush_buf, 8, g_dwin_flush_sent);

        if (g_dwin_flush_sent >= 8)
        {
            g_dwin_flush_pending = 0;
            g_dwin_flush_sent = 0;
        }
        return;
    }

    /* 没有待回写请求 */
    if (!g_dwin_need_flush) return;

    /* 限频：距离上次 flush 太近则跳过 */
    if ((uint32_t)(g_ms - g_last_flush_ms) < DWIN_FLUSH_MIN_INTERVAL_MS) return;

    g_dwin_need_flush = 0;
    g_last_flush_ms = g_ms;

    /* 构建写帧 */
    uint8_t tmp[8];
    DWIN_BuildWrite16(g_dwin_flush_vp, g_dwin_flush_val, tmp);

#if DEBUG_PRINT_TX_FRAME
    /* 调试：打印 TX 帧（阻塞！建议调试阶段使用） */
    U0_PrintStr("[TXF] ");
    U0_PrintHexBuf(tmp, 8);
    U0_PrintStr("\r\n");
#endif

    /* 缓存到 flush_buf，并启动 NB 发送 */
    for (uint8_t i = 0; i < 8; i++) g_dwin_flush_buf[i] = tmp[i];
    g_dwin_flush_sent = 0;
    g_dwin_flush_pending = 1;

    /* 立刻尝试推进一次（能发多少发多少） */
    g_dwin_flush_sent =
        UART1_SendBuf_NB_Progress((const uint8_t *)g_dwin_flush_buf, 8, g_dwin_flush_sent);

    if (g_dwin_flush_sent >= 8)
    {
        g_dwin_flush_pending = 0;
        g_dwin_flush_sent = 0;
    }
}

/* ================== Touch 协议构建（保持原样） ==================
 *
 * Touch 控制寄存器（DWIN 触摸控制区）地址：0x00B0
 * 相关帧由 drv_touch 调用，这里只负责“帧格式构建”
 */
#define DWIN_ADDR_TOUCH_CTL 0x00B0

/*********************************************************************
 * @fn      DWIN_BuildTouchCtl
 *
 * @brief   构建触摸控件使能/禁用控制帧（写 0x00B0）
 *
 * @details
 *  14字节格式：
 *   5A A5 0B 82 00 B0   5A A5   pageH pageL  order  key  enH enL
 *
 *  - 0x0B : payload len = 11
 *  - 0x82 : write
 *  - 00 B0: address
 *  - 5A A5: token（DWIN 协议特定）
 *  - page : 页号
 *  - order: 控件顺序号（0..N）
 *  - key  : 功能键码（增量/变量录入等，由上层决定）
 *  - en   : 0000=禁用，0001=启用
 *
 * @param   page     - 页面号
 * @param   order    - 控件顺序号
 * @param   keycode  - 功能键码
 * @param   enable01 - 0x0000/0x0001
 * @param   out14    - [out] 输出 14 字节帧
 * @return  none
 *********************************************************************/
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

/*********************************************************************
 * @fn      DWIN_BuildReadB0
 *
 * @brief   构建读取 0x00B0 的读帧（用于确认是否已清零/生效）
 *
 * @details
 *  7字节格式：
 *    5A A5 04 83 00 B0 01
 *
 *  - 04 : payload len = 4
 *  - 83 : read
 *  - 00 B0 : address
 *  - 01 : 读取长度（word count 或固定协议字段，依你手册）
 *
 * @param   out7 - [out] 输出 7 字节帧
 * @return  none
 *********************************************************************/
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

/* ================== VP 映射表（无 switch） ==================
 *
 * 目的：
 *  - 把“屏幕 VP 写入/上报”转换为对系统变量的修改
 *  - 支持 clamp（min/max）
 *  - 支持 on_change 回调（修改后触发 PWM 更新/开关更新/锁屏流程）
 *
 * 设计选择：
 *  - 用表驱动而不是 switch：新增/修改 VP 只改表，不改逻辑
 */
typedef enum
{
    VP_U8 = 0,
    VP_U16 = 1
} vp_type_t;

typedef void (*vp_cb_t)(uint16_t vp);

typedef struct
{
    uint16_t vp;      // VP 地址
    vp_type_t type;   // 数据类型（u8/u16）
    void *ptr;        // 指向系统变量的指针
    uint16_t minv;    // clamp 下限
    uint16_t maxv;    // clamp 上限
    vp_cb_t on_change;// 写入后回调（可为 NULL）
} vp_map_t;

/* -------- on_change 回调：职责都是“置脏 + 触发外设更新” --------
 * 注意：这里依赖 drv_pwm/drv_switch/drv_touch 等模块提供的全局/接口：
 *  - PWM_SetFreq_kHz(), g_pwm_dirty
 *  - g_ramp_enable, g_ramp_elapsed_ms
 *  - Apply_SwitchPins_AndPrint()
 *  - Touch_RequestLock()
 */

static void OnFreqChanged(uint16_t vp)
{
    (void)vp;
    /* 频率变化：立刻配置 PWM 硬件，并标记 PWM 需要重算占空比 */
    PWM_SetFreq_kHz(pwm_freq_khz);
    g_pwm_dirty = 1;
}

static void OnRampChanged(uint16_t vp)
{
    (void)vp;
    /* 规范化 0/1，并重置 ramp 计时，使 ramp 从头开始 */
    g_ramp_enable = (g_ramp_enable ? 1 : 0);
    g_ramp_elapsed_ms = 0;
    g_pwm_dirty = 1;
}

static void OnParamChanged(uint16_t vp)
{
    (void)vp;
    /* 任意参数变更：让主循环重新计算 PWM 输出 */
    g_pwm_dirty = 1;
}

static void OnLaserChanged(uint16_t vp)
{
    (void)vp;
    /* 通道开关变化：输出立即更新（由 PWM_UpdateNow() 处理） */
    g_pwm_dirty = 1;
}

static void OnSwitchChanged(uint16_t vp)
{
    (void)vp;
    /* PA11/PA15 等开关变化：立即打到 GPIO，并可打印状态 */
    Apply_SwitchPins_AndPrint();
}

static void OnLockChanged(uint16_t vp)
{
    (void)vp;
    /* 锁屏开关变化：发起 Touch 锁/解锁流程（异步状态机在 drv_touch 内执行） */
    Touch_RequestLock(g_lock_sw);

    /* 可选：如果想锁屏瞬间立即关 PWM，可在这里 g_pwm_dirty=1 */
}

/* VP 映射表：
 *  - VP_xxx 常量来自 app_cfg.h（或你的 VP 定义区）
 *  - ptr 指向的变量来自 drv_pwm/drv_switch 等模块
 *  - min/max 用于 clamp
 *  - on_change 用于触发硬件更新或流程
 */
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

    /* PA11/PA15 等开关（0/1） */
    {VP_LASERPWR_SW, VP_U8,  (void *)&g_laserpwr_sw, 0, 1,    OnSwitchChanged},
    {VP_REDLIGHT_SW, VP_U8,  (void *)&g_redlight_sw, 0, 1,    OnSwitchChanged},

    /* 锁屏开关（0/1） */
    {VP_LOCK_SW,     VP_U8,  (void *)&g_lock_sw,     0, 1,    OnLockChanged  },
};

/*********************************************************************
 * @fn      VP_ApplyWrite
 *
 * @brief   应用一次 VP 写入（来自屏幕写入 0x82 或上报 0x83）
 *
 * @details
 *  - 查表匹配 vp
 *  - 对 val 做 clamp
 *  - 写入到目标变量（u8 或 u16）
 *  - 若 cmd==0x82（屏幕主动写入），则回写 clamp 值（防止 UI 输入越界）
 *    * cmd==0x83（屏幕上报）不回写，避免形成“上报->回写->上报”的震荡
 *  - 最后调用 on_change 回调（置脏/触发硬件更新/锁屏流程等）
 *
 * @param   vp   - VP 地址
 * @param   val  - 值（16-bit）
 * @param   cmd  - 0x82=write, 0x83=readback/report
 *
 * @return  1 = 命中并处理
 *          0 = 未命中（未知 VP）
 *********************************************************************/
static uint8_t VP_ApplyWrite(uint16_t vp, uint16_t val, uint8_t cmd)
{
    const uint16_t n = (uint16_t)(sizeof(g_vp_map) / sizeof(g_vp_map[0]));
    for (uint16_t i = 0; i < n; i++)
    {
        if (g_vp_map[i].vp != vp) continue;

        /* clamp：保证系统变量合法 */
        uint16_t v = clamp_u16(val, g_vp_map[i].minv, g_vp_map[i].maxv);

        /* 写入目标变量 */
        if (g_vp_map[i].type == VP_U8)
            *(uint8_t *)g_vp_map[i].ptr = (uint8_t)v;
        else
            *(uint16_t *)g_vp_map[i].ptr = v;

        /* 仅当屏幕“主动写入”(0x82)时回写 clamp 值：
         * - 防止 UI 输入非法后屏幕显示与系统真实值不一致
         * - 避免 0x83 上报回写导致震荡
         */
        if (cmd == 0x82)
        {
            if (g_vp_map[i].type == VP_U8)
                DWIN_MarkFlush(vp, *(uint8_t *)g_vp_map[i].ptr);
            else
                DWIN_MarkFlush(vp, *(uint16_t *)g_vp_map[i].ptr);
        }

        /* 触发回调（例如：PWM 更新/开关更新/锁屏流程） */
        if (g_vp_map[i].on_change) g_vp_map[i].on_change(vp);
        return 1;
    }
    return 0;
}

/* ================== DWIN RX：从 ring 取字节，稳健按帧解析 ==================
 *
 * 帧格式：
 *   5A A5 LEN  [LEN bytes payload]
 *   总长度 = 3 + LEN
 *
 * 本解析器特点：
 *  - 状态机逐字节解析，抗粘包/断包
 *  - 遇到异常 len（0 或超 buf）直接丢弃并重新同步
 *  - 只在主循环跑，不阻塞
 *
 * 解析结果：
 *  - 对 cmd=0x82/0x83 的 VP 帧解析出 addr/val 并调用 VP_ApplyWrite()
 *  - 对 0x00B0 的读回包（cmd=0x83 len=0x06 addr=0x00B0）优先截获给 drv_touch
 *  - 对 “OK 帧”（5A A5 03 82 4F 4B）做调试打印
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

    /* buf 用于暂存一帧数据（最大 64 字节） */
    static uint8_t  buf[64];
    static uint16_t idx = 0;        // 当前已收字节数
    static uint16_t frame_len = 0;  // 期望整帧长度
    static uint8_t  len = 0;        // payload len

#if DEBUG_PRINT_RX_FRAME && (DEBUG_FRAME_MIN_INTERVAL_MS > 0)
    static uint32_t last_print_ms = 0;
#endif

    uint8_t b;
    while (u1_rx_pop(&b))
    {
        switch (state)
        {
            case S_WAIT_5A:
                /* 寻找帧头 0x5A */
                if (b == 0x5A)
                {
                    buf[0] = b;
                    idx = 1;
                    state = S_WAIT_A5;
                }
                break;

            case S_WAIT_A5:
                /* 第二个帧头字节 0xA5 */
                if (b == 0xA5)
                {
                    buf[idx++] = b;
                    state = S_WAIT_LEN;
                }
                else if (b == 0x5A)
                {
                    /* 遇到连续 0x5A，可能是新帧开始：重同步 */
                    buf[0] = 0x5A;
                    idx = 1;
                    state = S_WAIT_A5;
                }
                else
                {
                    /* 帧头错误，重新找 0x5A */
                    state = S_WAIT_5A;
                }
                break;

            case S_WAIT_LEN:
                /* LEN：payload 字节数 */
                len = b;
                frame_len = (uint16_t)(3u + (uint16_t)len);

                /* 异常长度保护：len=0 或超过 buf 容量则丢弃并重新同步 */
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
                /* 继续收 payload */
                buf[idx++] = b;

                if (idx >= frame_len)
                {
                    /* 收到完整一帧，按需打印（注意：打印是阻塞的） */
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

                    /* payload 的第一个字节通常是 cmd（在 buf[3]） */
                    uint8_t cmd = buf[3];

                    /* ---- 特殊：OK 帧（调试） ----
                     * 5A A5 03 82 4F 4B
                     */
                    if (cmd == 0x82 && len == 0x03)
                    {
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
                    /* ---- 解析 VP 写入/上报帧 ----
                     * 常见两类：
                     *  - len=0x05：写 1 word（addr + value）
                     *  - len=0x06：读回/上报含“数量”字段（addr + count + value）
                     */
                    else if ((cmd == 0x82 || cmd == 0x83) && (len == 0x05 || len == 0x06))
                    {
                        uint16_t addr = ((uint16_t)buf[4] << 8) | buf[5];
                        uint16_t val = 0;

                        if (len == 0x05)
                        {
                            /* 5A A5 05 cmd addrH addrL valH valL */
                            val = ((uint16_t)buf[6] << 8) | buf[7];
                        }
                        else /* len == 0x06 */
                        {
                            /* 5A A5 06 cmd addrH addrL count valH valL */
                            val = ((uint16_t)buf[7] << 8) | buf[8];
                        }

                        /* ---- 优先截获 0x00B0 的读回包给 drv_touch ---- */
                        if (cmd == 0x83 && len == 0x06 && addr == 0x00B0)
                        {
                            /* buf[6] 是数量=0x01，buf[7..8] 是数据 */
                            Touch_OnB0Readback(val);
                        }
                        else
                        {
                            /* 普通 VP：写入到系统变量 + 可选回写 clamp + 触发回调 */
                            (void)VP_ApplyWrite(addr, val, cmd);
                        }
                    }

                    /* 复位状态机，等待下一帧 */
                    state = S_WAIT_5A;
                    idx = 0;
                    frame_len = 0;
                    len = 0;
                }
                break;

            default:
                /* 理论不会到这里，保险起见复位 */
                state = S_WAIT_5A;
                idx = 0;
                break;
        }
    }
}

/* ================== UART1 发送8字节帧 + UART0 镜像打印（可开关/可限频） ==================
 *
 * 这个发送接口主要用于“启动全量刷新”等低频场景：
 *  - UART1_SendString(fr,8)：阻塞发送给屏幕
 *  - 可选地用 UART0 打印出来做抓包/镜像
 *
 * 注意：
 *  - 这里是阻塞式发送，不适合高频路径（高频路径应使用 NB 发送）
 */
#define LOG_UART1_TX_FRAME 1    // 1=打印 0=不打印
#define LOG_UART1_TX_MIN_MS 0u  // 0=不限频；例如 50u 表示 50ms 最多打印一次

static void UART1_SendFrame8_WithLog(char *tag, uint8_t fr[8])
{
    /* 真正发送给屏幕（阻塞发送） */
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

/*********************************************************************
 * @fn      DWIN_UpdateOneVP_Blocking
 *
 * @brief   阻塞写一个 VP（UART1 给屏幕 + UART0 镜像抓包）
 *
 * @details
 *  - 用于启动/调试阶段的一次性刷屏（允许阻塞）
 *  - UART0 镜像便于串口助手抓包分析
 *
 * @param   vp   - VP 地址
 * @param   val  - 写入值
 * @return  none
 *********************************************************************/
static void DWIN_UpdateOneVP_Blocking(uint16_t vp, uint16_t val)
{
    uint8_t fr[8];
    DWIN_BuildWrite16(vp, val, fr);

    /* UART1：发给屏幕 */
    UART1_SendString(fr, 8);

    /* UART0：镜像打印（等价“抓包输出”） */
    UART0_SendString(fr, 8);
}

/*********************************************************************
 * @fn      DWIN_RefreshAll_ALL_U0U1
 *
 * @brief   启动时全量刷新（阻塞），把系统当前参数同步到屏幕
 *
 * @details
 *  - 把关键 VP 全部写一遍
 *  - UART1 发给屏幕，UART0 镜像输出便于抓包
 *
 * 注意：
 *  - 这是阻塞动作，建议只在上电初始化时调用一次
 *  - 刷新的 VP 集合应与 UI 页面内容保持一致
 *
 * @param   none
 * @return  none
 *********************************************************************/
void DWIN_RefreshAll_ALL_U0U1(void)
{
    /* PWM 频率 */
    DWIN_UpdateOneVP_Blocking(VP_PWM_FREQ, pwm_freq_khz);

    /* 默认占空比 */
    DWIN_UpdateOneVP_Blocking(VP_CH1_DEFAULT, pwm[0].duty_default);
    DWIN_UpdateOneVP_Blocking(VP_CH2_DEFAULT, pwm[1].duty_default);
    DWIN_UpdateOneVP_Blocking(VP_CH3_DEFAULT, pwm[2].duty_default);

    /* ramp start */
    DWIN_UpdateOneVP_Blocking(VP_CH1_START, pwm[0].duty_start);
    DWIN_UpdateOneVP_Blocking(VP_CH2_START, pwm[1].duty_start);
    DWIN_UpdateOneVP_Blocking(VP_CH3_START, pwm[2].duty_start);

    /* ramp end */
    DWIN_UpdateOneVP_Blocking(VP_CH1_END, pwm[0].duty_end);
    DWIN_UpdateOneVP_Blocking(VP_CH2_END, pwm[1].duty_end);
    DWIN_UpdateOneVP_Blocking(VP_CH3_END, pwm[2].duty_end);

    /* ramp time */
    DWIN_UpdateOneVP_Blocking(VP_CH1_TIME, pwm[0].ramp_time_s);
    DWIN_UpdateOneVP_Blocking(VP_CH2_TIME, pwm[1].ramp_time_s);
    DWIN_UpdateOneVP_Blocking(VP_CH3_TIME, pwm[2].ramp_time_s);

    /* ramp enable */
    DWIN_UpdateOneVP_Blocking(VP_RAMP_ENABLE, g_ramp_enable);

    /* 三通道激光开关 */
    DWIN_UpdateOneVP_Blocking(VP_LASER1_SW, g_laser_en[0]);
    DWIN_UpdateOneVP_Blocking(VP_LASER2_SW, g_laser_en[1]);
    DWIN_UpdateOneVP_Blocking(VP_LASER3_SW, g_laser_en[2]);

    /* 供电/红光开关 */
    DWIN_UpdateOneVP_Blocking(VP_LASERPWR_SW, g_laserpwr_sw);
    DWIN_UpdateOneVP_Blocking(VP_REDLIGHT_SW, g_redlight_sw);

    /* 锁屏开关 */
    DWIN_UpdateOneVP_Blocking(VP_LOCK_SW, g_lock_sw);
}
