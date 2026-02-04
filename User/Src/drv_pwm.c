#include "../Inc/drv_pwm.h"

#include "CH59x_common.h"
#include "../Inc/app_cfg.h"
#include "../Inc/app_util.h"

/* ================== PWM 数据 ================== */
pwm_ch_t pwm[3] = {
    {10, 10, 10, 0},
    {50, 50, 50, 0},
    {80, 80, 80, 0},
};

uint16_t pwm_freq_khz = 20;
volatile uint8_t g_ramp_enable = 0;
volatile uint32_t g_ramp_elapsed_ms = 0;  //  用毫秒
volatile uint8_t g_pwm_dirty = 1;

volatile uint8_t g_laser_en[3] = {1, 1, 1};  // [0]=CH1(PA13/PWM5) [1]=CH2(PA12/PWM4) [2]=CH3(PB4/PWM7)

/* ================== PWM 控制 ================== */
void PWM_SetFreq_kHz(uint16_t khz)
{
    khz = clamp_u16(khz, 1, 50);
    uint32_t cyc = SYS_CLK / (PWM_CLK_DIV * (uint32_t)khz * 1000UL) - 1;
    if (cyc > PWM_MAX_CYC) cyc = PWM_MAX_CYC;
    PWMX_16bit_CycleCfg((uint16_t)cyc);
}

// 更精细
/* b1/b2/b3：亮度（=PWM_OUT 高电平占空比）x10000，0=灭，10000=最亮 */
static void PWM_ApplyDuty_x10000(uint16_t b1, uint16_t b2, uint16_t b3)
{
    uint32_t cyc = R32_PWM_REG_CYCLE + 1;

    if (b1 > 10000) b1 = 10000;
    if (b2 > 10000) b2 = 10000;
    if (b3 > 10000) b3 = 10000;

    // Low_Level: da = 低电平有效时间
    // b(亮度)=PWM_OUT高占空比  -> MCU低时间占比 -> da
    uint16_t da1 = (uint16_t)((cyc * (uint32_t)b1) / 10000u);
    uint16_t da2 = (uint16_t)((cyc * (uint32_t)b2) / 10000u);
    uint16_t da3 = (uint16_t)((cyc * (uint32_t)b3) / 10000u);

    // 极限处理：避免 da==cyc 导致全周期都“有效”（有些PWM实现会异常）
    if (da1 >= cyc) da1 = cyc - 1;
    if (da2 >= cyc) da2 = cyc - 1;
    if (da3 >= cyc) da3 = cyc - 1;

    PWMX_16bit_ACTOUT(PWM_CH1_OUT, da1, Low_Level, ENABLE);
    PWMX_16bit_ACTOUT(PWM_CH2_OUT, da2, Low_Level, ENABLE);
    PWMX_16bit_ACTOUT(PWM_CH3_OUT, da3, Low_Level, ENABLE);
}

// 更精细
/* start/end 仍然是 0~100（来自屏幕），但返回 0~10000（0.01%） */
static uint16_t Ramp_Compute_x10000(uint8_t startP, uint8_t endP, uint16_t total_s, uint32_t elapsed_ms)
{
    if (total_s == 0) return (uint16_t)endP * 100u;

    uint32_t total_ms = (uint32_t)total_s * 1000u;
    if (elapsed_ms >= total_ms) return (uint16_t)endP * 100u;

    int64_t sp = (int64_t)startP * 100;  // 0~10000
    int64_t ep = (int64_t)endP * 100;    // 0~10000
    int64_t diff = ep - sp;

    int64_t p = sp + (diff * (int64_t)elapsed_ms) / (int64_t)total_ms;

    if (p < 0) p = 0;
    if (p > 10000) p = 10000;
    return (uint16_t)p;
}

void PWM_UpdateNow(void)
{
    /* h1/h2/h3：PWM_OUT(5V那根线) 的高电平占比 x10000（屏幕语义） */
    uint16_t h1, h2, h3;

    if (g_ramp_enable == 0)
    {
        h1 = (uint16_t)pwm[0].duty_default * 100u;  // CH1
        h2 = (uint16_t)pwm[1].duty_default * 100u;  // CH2
        h3 = (uint16_t)pwm[2].duty_default * 100u;  // CH3
    }
    else
    {
        h1 = Ramp_Compute_x10000(pwm[0].duty_start, pwm[0].duty_end, pwm[0].ramp_time_s, g_ramp_elapsed_ms);
        h2 = Ramp_Compute_x10000(pwm[1].duty_start, pwm[1].duty_end, pwm[1].ramp_time_s, g_ramp_elapsed_ms);
        h3 = Ramp_Compute_x10000(pwm[2].duty_start, pwm[2].duty_end, pwm[2].ramp_time_s, g_ramp_elapsed_ms);
    }

    /* 通道开关：关=输出全低（PWM_OUT=0V => 高电平占比=0） */
    if (!g_laser_en[0]) h1 = 0;
    if (!g_laser_en[1]) h2 = 0;
    if (!g_laser_en[2]) h3 = 0;

    PWM_ApplyDuty_x10000(h1, h2, h3);
}

void PWM_Init(void)
{
    GPIOA_ModeCfg(GPIO_Pin_13 | GPIO_Pin_12, GPIO_ModeOut_PP_5mA);
    GPIOB_ModeCfg(GPIO_Pin_4, GPIO_ModeOut_PP_5mA);

    PWMX_CLKCfg(PWM_CLK_DIV);
    PWM_SetFreq_kHz(pwm_freq_khz);
    PWM_UpdateNow();
}
