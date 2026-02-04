#pragma once
#include <stdint.h>
#include "CH59x_common.h"

/* ================== 宏定义 ================== */
#define SYS_CLK 60000000UL
#define PWM_CLK_DIV 4
#define PWM_MAX_CYC 59999
#define PWM_OUT_INVERTED 1  // 1=你的NPN下拉+上拉5V，PWM_OUT高电平占比与MCU相反

/* ===== 物理通道定义 =====
 * CH1: PWM1_OUT -> PA13 -> CH_PWM5
 * CH2: PWM2_OUT -> PA12 -> CH_PWM4
 * CH3: PWM3_OUT -> PB4  -> CH_PWM7
 */
#define PWM_CH1_OUT CH_PWM5  // PA13
#define PWM_CH2_OUT CH_PWM4  // PA12
#define PWM_CH3_OUT CH_PWM7  // PB4

#define PWM_CH1_PIN GPIO_Pin_13
#define PWM_CH2_PIN GPIO_Pin_12
#define PWM_CH3_PIN GPIO_Pin_4

#define DWIN_REFRESH_ON_BOOT 1

/* ================== 调试开关 ================== */
/* 真正追求“及时响应”时：建议全部关掉 */
#define DEBUG_PRINT_RX_FRAME 1
#define DEBUG_PRINT_TX_FRAME 1

/* 如果开帧打印：限制每多少ms最多打印一帧（0=不限；注意阻塞打印会拖慢） */
#define DEBUG_FRAME_MIN_INTERVAL_MS 0u

/* ================== DWIN VP 地址 ================== */
#define VP_PWM_FREQ 0x0800

#define VP_CH1_DEFAULT 0x0500
#define VP_CH2_DEFAULT 0x0510
#define VP_CH3_DEFAULT 0x0520

#define VP_CH1_START 0x0600
#define VP_CH2_START 0x0610
#define VP_CH3_START 0x0620

#define VP_CH1_END 0x0700
#define VP_CH2_END 0x0710
#define VP_CH3_END 0x0720

#define VP_CH1_TIME 0x0900
#define VP_CH2_TIME 0x0910
#define VP_CH3_TIME 0x0920

#define VP_RAMP_ENABLE 0x0400

/* 只先 define：暂不处理 */
#define VP_LASER1_SW 0x0100
#define VP_LASER2_SW 0x0200
#define VP_LASER3_SW 0x0300
#define VP_REDLIGHT_SW 0x0410
#define VP_LASERPWR_SW 0x0420
#define VP_LOCK_SW 0x0430

// pwm更新时间
#define RAMP_UPDATE_MS 10u  // 改成 20u 就是 20ms 更新

/* ================== PA11/PA15 开关输出 ================== */
#define LASERPWR_PIN GPIO_Pin_11  // PA11
#define REDLIGHT_PIN GPIO_Pin_15  // PA15

/* ================== DWIN 局部回写（限频 + 非阻塞） ================== */
#define DWIN_FLUSH_MIN_INTERVAL_MS 50u  // 建议 50~100ms
