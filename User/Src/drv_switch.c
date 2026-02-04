#include "../Inc/drv_switch.h"
#include "CH59x_common.h"
#include "../Inc/app_cfg.h"
#include "../Inc/bsp_uart0.h"


#include <stdio.h>

volatile uint8_t g_laserpwr_sw = 0;  // VP 0x0420
volatile uint8_t g_redlight_sw = 0;  // VP 0x0410

void GPIO_SwitchOut_Init(void)
{
    /* 推挽输出，默认拉低 */
    GPIOA_ModeCfg(LASERPWR_PIN | REDLIGHT_PIN, GPIO_ModeOut_PP_5mA);
    GPIOA_ResetBits(LASERPWR_PIN | REDLIGHT_PIN);
}

void Apply_SwitchPins_AndPrint(void)
{
    /* 0/1 映射到电平：1=高 0=低 */
    if (g_laserpwr_sw)
        GPIOA_SetBits(LASERPWR_PIN);
    else
        GPIOA_ResetBits(LASERPWR_PIN);

    if (g_redlight_sw)
        GPIOA_SetBits(REDLIGHT_PIN);
    else
        GPIOA_ResetBits(REDLIGHT_PIN);

    char s[80];
    sprintf(s, "SW: RED=%u(PA15=%s)  LASERPWR=%u(PA11=%s)\r\n",
            (unsigned)g_redlight_sw, g_redlight_sw ? "H" : "L",
            (unsigned)g_laserpwr_sw, g_laserpwr_sw ? "H" : "L");
    U0_PrintStr(s);
}
