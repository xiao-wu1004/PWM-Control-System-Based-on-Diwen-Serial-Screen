#include "../Inc/drv_pwm.h"

#include "CH59x_common.h"
#include "../Inc/app_cfg.h"
#include "../Inc/app_util.h"

/* =====================================================================
 * drv_pwm.c 作用/定位：
 * ---------------------------------------------------------------------
 * PWM 输出驱动层（CH591D / PWM4,PWM5,PWM7），负责：
 *  1) PWM 频率配置（kHz）
 *  2) 三路亮度输出：以“PWM_OUT（外部5V那根线）的高电平占比”为语义
 *  3) ramp（渐变）计算：按 start/end/time 和 elapsed_ms 计算当前亮度
 *  4) 通道开关：g_laser_en[i]==0 时强制亮度为 0
 *
 * 设计原则：
 *  - 无 delay / 无阻塞
 *  - 参数变化后置 g_pwm_dirty，主循环调用 PWM_UpdateNow() 立即生效
 *  - 把 0~100% 的粗粒度转换成 0~10000（0.01%）更平滑
 *
 * 依赖：
 *  - app_cfg.h 提供：SYS_CLK / PWM_CLK_DIV / PWM_MAX_CYC / PWM_CHx_OUT 等宏
 *  - app_util.h 提供：clamp_u16()
 *  - WCH 库提供：PWMX_CLKCfg / PWMX_16bit_CycleCfg / PWMX_16bit_ACTOUT 等
 * =====================================================================*/

/* ================== PWM 数据（被其它模块引用的全局参数） ==================
 *
 * pwm[]：
 *  - duty_default：ramp 关闭时的固定亮度（0..100）
 *  - duty_start/end：ramp 开启时的起止亮度（0..100）
 *  - ramp_time_s：ramp 总时长（秒）
 *
 * 注意：
 *  - 这些变量被 drv_dwin 的 VP 映射表直接写入（通过指针）
 *  - 因此它们必须是“全局可见且地址稳定”的对象
 */
pwm_ch_t pwm[3] = {
    {10, 10, 10, 0},
    {50, 50, 50, 0},
    {80, 80, 80, 0},
};

/* PWM 频率（kHz），屏幕写入后由 OnFreqChanged() 调用 PWM_SetFreq_kHz() 立刻生效 */
uint16_t pwm_freq_khz = 20;

/* ramp 控制与状态（由 1ms tick 推进 elapsed_ms） */
volatile uint8_t g_ramp_enable = 0;       // 0=关闭渐变 1=开启渐变
volatile uint32_t g_ramp_elapsed_ms = 0;  // 渐变已运行时间（ms），由定时器累计
volatile uint8_t g_pwm_dirty = 1;         // 参数变化“置脏”，主循环看到后调用 PWM_UpdateNow()

/* 三路通道开关：0=关闭该路输出（强制亮度=0） */
volatile uint8_t g_laser_en[3] = {1, 1, 1};  // [0]=CH1(PA13/PWM5) [1]=CH2(PA12/PWM4) [2]=CH3(PB4/PWM7)

/* ================== PWM 控制 ==================
 *
 * PWM_SetFreq_kHz()：
 *  - 输入单位 kHz（1..50）
 *  - 计算并配置 PWM cycle（R32_PWM_REG_CYCLE）
 *
 * 计算公式：
 *  cyc = SYS_CLK / (PWM_CLK_DIV * khz * 1000) - 1
 *
 * 解释：
 *  - PWMX_CLKCfg(PWM_CLK_DIV) 会对 PWM 时钟做分频
 *  - WCH PWM 的 cycle 寄存器通常表示 (周期计数-1)
 */
void PWM_SetFreq_kHz (uint16_t khz)
{
    /* clamp：避免屏幕写入不合法频率 */
    khz = clamp_u16 (khz, 1, 50);

    /* 计算 cycle（注意单位换算：kHz->Hz） */
    uint32_t cyc = SYS_CLK / (PWM_CLK_DIV * (uint32_t)khz * 1000UL) - 1;

    /* cycle 上限保护：避免溢出或超出硬件可配置范围 */
    if (cyc > PWM_MAX_CYC)
        cyc = PWM_MAX_CYC;

    /* 配置 PWM 全局周期 */
    PWMX_16bit_CycleCfg ((uint16_t)cyc);
}

/* =====================================================================
 * PWM_ApplyDuty_x10000（内部函数）
 * ---------------------------------------------------------------------
 * 输入 b1/b2/b3：
 *  - “PWM_OUT（外部5V线）的高电平占比” * 10000
 *  - 0    = 全灭（0.00%）
 *  - 10000= 最亮（100.00%）
 *
 * 输出到硬件：
 *  - 由于你的硬件是 NPN 下拉 + 5V 上拉（反相逻辑）
 *  - 你在 PWM 硬件里选的是 Low_Level 有效：
 *      da = 低电平有效时间（占周期的比例）
 *
 * 你在注释里写：
 *  “b(亮度)=PWM_OUT 高占空比 -> MCU 低时间占比 -> da”
 *  这体现了：
 *    外部 5V PWM_OUT 的“高电平亮度”对应 MCU 输出的“低电平时间”
 *
 * 极限处理：
 *  - da==cyc 时可能导致一些 PWM 实现异常（全周期有效）
 *  - 因此强制 da <= cyc-1
 * =====================================================================*/
static void PWM_ApplyDuty_x10000 (uint16_t b1, uint16_t b2, uint16_t b3)
{
    /* 当前 PWM 周期计数 = R32_PWM_REG_CYCLE + 1 */
    uint32_t cyc = R32_PWM_REG_CYCLE + 1;

    /* clamp：防御性保护 */
    if (b1 > 10000)
        b1 = 10000;
    if (b2 > 10000)
        b2 = 10000;
    if (b3 > 10000)
        b3 = 10000;

    /* 计算 Low_Level 有效时间 da（单位：计数） */
    uint16_t da1 = (uint16_t)((cyc * (uint32_t)b1) / 10000u);
    uint16_t da2 = (uint16_t)((cyc * (uint32_t)b2) / 10000u);
    uint16_t da3 = (uint16_t)((cyc * (uint32_t)b3) / 10000u);

    /* 极限处理：避免 da == cyc */
    if (da1 >= cyc)
        da1 = cyc - 1;
    if (da2 >= cyc)
        da2 = cyc - 1;
    if (da3 >= cyc)
        da3 = cyc - 1;

    /* 配置三路 PWM 输出通道
     * - PWM_CHx_OUT 的定义来自 app_cfg.h（你映射到 CH_PWM4/5/7）
     * - Low_Level 表示低电平有效（符合你的反相输出电路）
     */
    PWMX_16bit_ACTOUT (PWM_CH1_OUT, da1, Low_Level, ENABLE);
    PWMX_16bit_ACTOUT (PWM_CH2_OUT, da2, Low_Level, ENABLE);
    PWMX_16bit_ACTOUT (PWM_CH3_OUT, da3, Low_Level, ENABLE);
}

/* =====================================================================
 * Ramp_Compute_x10000（内部函数）
 * ---------------------------------------------------------------------
 * 输入：
 *  - startP/endP：0..100（来自屏幕输入）
 *  - total_s：渐变总时长（秒）
 *  - elapsed_ms：已运行时间（毫秒）
 *
 * 输出：
 *  - 当前亮度（0..10000）对应 0.01% 精度
 *
 * 行为：
 *  - total_s==0：直接返回 end（认为无需渐变）
 *  - elapsed >= total：直接返回 end（渐变完成）
 *  - 否则按线性插值计算
 *
 * 用 int64 做中间计算：
 *  - 防止 diff * elapsed_ms 溢出（尤其 total_ms 大时）
 * =====================================================================*/
static uint16_t Ramp_Compute_x10000 (uint8_t startP, uint8_t endP, uint16_t total_s, uint32_t elapsed_ms)
{
    if (total_s == 0)
        return (uint16_t)endP * 100u;

    uint32_t total_ms = (uint32_t)total_s * 1000u;
    if (elapsed_ms >= total_ms)
        return (uint16_t)endP * 100u;

    int64_t sp = (int64_t)startP * 100;  // 0..10000
    int64_t ep = (int64_t)endP * 100;    // 0..10000
    int64_t diff = ep - sp;

    /* 线性插值：sp + diff*(t/T) */
    int64_t p = sp + (diff * (int64_t)elapsed_ms) / (int64_t)total_ms;

    /* clamp */
    if (p < 0)
        p = 0;
    if (p > 10000)
        p = 10000;
    return (uint16_t)p;
}

/*********************************************************************
 * @fn      PWM_UpdateNow
 *
 * @brief   依据当前参数（default 或 ramp）计算三路亮度并写入 PWM 硬件
 *
 * @details
 *  - 若 ramp 关闭：使用 duty_default（0..100）
 *  - 若 ramp 开启：按 start/end/time + g_ramp_elapsed_ms 计算当前亮度
 *  - 最后按 g_laser_en[] 进行通道强制关闭
 *  - 输出亮度以 PWM_OUT 高电平占比 x10000 为语义（更精细）
 *
 * 典型调用时机：
 *  - 主循环检测到 g_pwm_dirty==1 时调用一次并清零
 *  - 启动初始化 PWM_Init() 内部调用一次
 *
 * @param   none
 * @return  none
 *********************************************************************/
void PWM_UpdateNow (void)
{
    /* h1/h2/h3：PWM_OUT(外部5V线) 的高电平占比 x10000（屏幕语义） */
    uint16_t h1, h2, h3;

    if (g_ramp_enable == 0)
    {
        /* ramp 关闭：使用默认亮度 */
        h1 = (uint16_t)pwm[0].duty_default * 100u;  // CH1
        h2 = (uint16_t)pwm[1].duty_default * 100u;  // CH2
        h3 = (uint16_t)pwm[2].duty_default * 100u;  // CH3
    }
    else
    {
        /* ramp 开启：线性插值 */
        h1 = Ramp_Compute_x10000 (pwm[0].duty_start, pwm[0].duty_end, pwm[0].ramp_time_s, g_ramp_elapsed_ms);
        h2 = Ramp_Compute_x10000 (pwm[1].duty_start, pwm[1].duty_end, pwm[1].ramp_time_s, g_ramp_elapsed_ms);
        h3 = Ramp_Compute_x10000 (pwm[2].duty_start, pwm[2].duty_end, pwm[2].ramp_time_s, g_ramp_elapsed_ms);
    }

    /* 通道开关：关闭则强制输出 0（等价灭灯） */
    if (!g_laser_en[0])
        h1 = 0;
    if (!g_laser_en[1])
        h2 = 0;
    if (!g_laser_en[2])
        h3 = 0;

    /* 写入 PWM 硬件 */
    PWM_ApplyDuty_x10000 (h1, h2, h3);
}

/*********************************************************************
 * @fn      PWM_Init
 *
 * @brief   初始化 PWM 相关 GPIO 和 PWM 模块，并输出一次当前亮度
 *
 * @details
 *  - 先把 PA13/PA12/PB4 配置为推挽输出（WCH PWM 复用/输出常用做法）
 *  - 配置 PWM 时钟分频
 *  - 设置初始频率
 *  - 调用 PWM_UpdateNow() 输出初始亮度
 *
 * 注意：
 *  - 如果你的 PWM 引脚需要配置成“复用功能”，则应按 WCH 的 PWM IO 复用要求调整
 *    （你当前工程的方式可能是库函数内部完成/或该芯片默认映射）
 *
 * @param   none
 * @return  none
 *********************************************************************/
void PWM_Init (void)
{
    /* 配置三路 PWM 引脚为输出（对应 PWM5/4/7） */
    GPIOA_ModeCfg (GPIO_Pin_13 | GPIO_Pin_12, GPIO_ModeOut_PP_5mA);
    GPIOB_ModeCfg (GPIO_Pin_4, GPIO_ModeOut_PP_5mA);

    /* PWM 时钟分频 */
    PWMX_CLKCfg (PWM_CLK_DIV);

    /* 设置初始频率并输出一次 */
    PWM_SetFreq_kHz (pwm_freq_khz);
    PWM_UpdateNow();
}
