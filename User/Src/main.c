/********************************** CH591D **********************************
 * main.c (ONLY main)
 *****************************************************************************/

#include "CH59x_common.h"
#include "../Inc/drv_led.h"

#include "../Inc/app_cfg.h"
#include "../Inc/bsp_time.h"
#include "../Inc/bsp_uart0.h"
#include "../Inc/bsp_uart1.h"

#include "../Inc/drv_pwm.h"
#include "../Inc/drv_switch.h"
#include "../Inc/drv_dwin.h"
#include "../Inc/drv_touch.h"

#include "../Inc/app_task.h"

int main (void)
{
    SetSysClock (CLK_SOURCE_PLL_60MHz);

    UART1_Init_IRQ_RX();
    UART0_Init();
    PWM_Init();
    GPIO_SwitchOut_Init();
    TMR1_Init_1ms();

    U0_PrintStr ("BOOT OK\r\n");

#if DWIN_REFRESH_ON_BOOT
    /* 等屏幕上电稳定一点：用g_ms等待3000ms，不用延时 */
    uint32_t t0 = g_ms;
    while ((uint32_t)(g_ms - t0) < 3000u)
    { /* nop */
    }
#endif

    DWIN_RefreshAll_ALL_U0U1();
    LED_Init();
    LED_SetMode(LED_ON);
    while (1)
    {
        App_Task();
    }
}
