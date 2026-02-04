#include "../Inc/drv_switch.h"
#include "CH59x_common.h"
#include "../Inc/app_cfg.h"
#include "../Inc/bsp_uart0.h"

#include <stdio.h>

/* =====================================================================
 * drv_switch.c 作用/定位：
 * ---------------------------------------------------------------------
 * 板级“开关输出”驱动层，负责把屏幕 VP 的 0/1 状态映射到 MCU GPIO 输出。
 *
 * 当前包含两路开关：
 *  - LASERPWR：PA11（VP 0x0420）  -> 控制激光供电开关（或 MOSFET/使能脚）
 *  - REDLIGHT：PA15（VP 0x0410） -> 控制红光通道开关（或使能脚）
 *
 * 设计原则：
 *  - 0/1 直接映射为 GPIO 低/高电平（1=高，0=低）
 *  - 初始化默认关闭（输出拉低），防止上电误动作
 *  - Apply_SwitchPins_AndPrint() 可在 VP 写入回调中调用，实现“立刻生效”
 *
 * 依赖：
 *  - app_cfg.h 提供 LASERPWR_PIN / REDLIGHT_PIN 引脚宏
 *  - bsp_uart0.h 提供 U0_PrintStr() 调试输出
 * =====================================================================*/

/* ================== 全局开关状态（被 VP 映射表直接写入） ==================
 *
 * 这两个变量通常由 drv_dwin 的 VP_ApplyWrite() 写入，
 * 也可能被别的逻辑层直接写入（例如默认配置、测试模式）。
 *
 * volatile 原因：
 *  - 这些值可能在不同上下文（主循环不同模块）被修改/读取
 *  - 更重要的是：它们经常与“硬件状态”绑定，保持访问不被优化合并更安全
 */
volatile uint8_t g_laserpwr_sw = 0;  // VP 0x0420：激光电源开关（0=关 1=开）
volatile uint8_t g_redlight_sw = 0;  // VP 0x0410：红光开关（0=关 1=开）

/*********************************************************************
 * @fn      GPIO_SwitchOut_Init
 *
 * @brief   初始化开关输出引脚（PA11/PA15），并默认关闭输出
 *
 * @details
 *  - 配置为推挽输出（GPIO_ModeOut_PP_5mA）
 *  - 立即拉低两路输出，保证上电默认“安全态”
 *
 * 典型调用：
 *  - main() 初始化阶段调用一次
 *
 * @param   none
 * @return  none
 *********************************************************************/
void GPIO_SwitchOut_Init (void)
{
    /* 推挽输出，默认拉低（关闭） */
    GPIOA_ModeCfg (LASERPWR_PIN | REDLIGHT_PIN, GPIO_ModeOut_PP_5mA);
    GPIOA_ResetBits (LASERPWR_PIN | REDLIGHT_PIN);
}

/*********************************************************************
 * @fn      Apply_SwitchPins_AndPrint
 *
 * @brief   将 g_laserpwr_sw / g_redlight_sw 状态立即应用到 GPIO 引脚，并打印状态
 *
 * @details
 *  - 0/1 -> 电平：
 *      1 => GPIO 高电平
 *      0 => GPIO 低电平
 *
 *  - 打印输出用于调试确认（注意：U0_PrintStr 是阻塞的）
 *
 * 典型调用：
 *  - drv_dwin 的 OnSwitchChanged() 回调内调用（屏幕改值后立即生效）
 *  - 或者你的业务逻辑改开关后，手动调用一次刷新硬件状态
 *
 * 风险/注意：
 *  - sprintf + U0_PrintStr 都是阻塞操作：
 *      如果你追求“极致及时响应”，建议加宏开关或限频输出
 *  - s[80] 目前格式字符串长度是够的，但如果以后扩展字段要注意溢出风险
 *
 * @param   none
 * @return  none
 *********************************************************************/
void Apply_SwitchPins_AndPrint (void)
{
    /* 0/1 映射到电平：1=高 0=低 */
    if (g_laserpwr_sw)
        GPIOA_SetBits (LASERPWR_PIN);
    else
        GPIOA_ResetBits (LASERPWR_PIN);

    if (g_redlight_sw)
        GPIOA_SetBits (REDLIGHT_PIN);
    else
        GPIOA_ResetBits (REDLIGHT_PIN);

    /* 调试打印当前开关状态（H/L 映射真实输出电平） */
    char s[80];
    sprintf (s, "SW: RED=%u(PA15=%s)  LASERPWR=%u(PA11=%s)\r\n",
             (unsigned)g_redlight_sw, g_redlight_sw ? "H" : "L",
             (unsigned)g_laserpwr_sw, g_laserpwr_sw ? "H" : "L");
    U0_PrintStr (s);
}
