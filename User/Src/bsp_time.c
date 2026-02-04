#include "../Inc/../Inc/bsp_time.h"

#include "CH59x_common.h"
#include "../Inc/../Inc/app_cfg.h"

#include "../Inc/../Inc/drv_pwm.h"  // 为了访问 g_ramp_enable / g_ramp_elapsed_ms / g_pwm_dirty

volatile uint32_t g_ms = 0;

/* ================== TMR1 1ms tick（按官方示例写法） ================== */
void TMR1_Init_1ms(void)
{
    TMR1_TimerInit(FREQ_SYS / 1000);        // 1ms
    TMR1_ITCfg(ENABLE, TMR0_3_IT_CYC_END);  // 周期结束中断
    PFIC_EnableIRQ(TMR1_IRQn);
}

/* ================== IRQ：TMR1（按官方示例清flag） ================== */
__INTERRUPT
__HIGH_CODE
void TMR1_IRQHandler(void)
{
    if (TMR1_GetITFlag(TMR0_3_IT_CYC_END))
    {
        TMR1_ClearITFlag(TMR0_3_IT_CYC_END);

        g_ms++;

        /* 每1000ms推进一次 ramp 秒计时 */
        /* ? 每 RAMP_UPDATE_MS 推进一次 ramp（毫秒级） */
        static uint16_t acc_ms = 0;
        acc_ms++;

        if (acc_ms >= RAMP_UPDATE_MS)
        {
            acc_ms = 0;

            if (g_ramp_enable)
            {
                g_ramp_elapsed_ms += RAMP_UPDATE_MS;
                g_pwm_dirty = 1;
            }
        }
    }
}
