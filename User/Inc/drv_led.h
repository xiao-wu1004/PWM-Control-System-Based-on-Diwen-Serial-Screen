#pragma once
#include <stdint.h>

/* LED 模式 */
typedef enum
{
    LED_OFF = 0,
    LED_ON,

    LED_BLINK_1HZ,      // 1Hz 闪烁
    LED_BLINK_2HZ,      // 2Hz 闪烁
    LED_BLINK_FAST,    // 快闪（5Hz）

    LED_HEARTBEAT,     // 心跳灯
    LED_DOUBLE_BLINK,  // 双闪
    LED_BREATH,        // 呼吸灯（伪）

} led_mode_t;

void LED_Init(void);
void LED_SetMode(led_mode_t mode);
void LED_Task(void);   // 每次主循环调用
