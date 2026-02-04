#include "../Inc/drv_led.h"
#include "CH59x_common.h"
#include "../Inc/bsp_time.h"   // g_ms

#define LED_PIN GPIO_Pin_14  // PA14

static led_mode_t g_led_mode = LED_OFF;
static uint8_t g_led_state = 0;
static uint32_t g_led_t0 = 0;
static uint8_t g_step = 0;

/* ================== 底层控制 ================== */
static inline void LED_On(void)
{
    GPIOA_SetBits(LED_PIN);
    g_led_state = 1;
}

static inline void LED_Off(void)
{
    GPIOA_ResetBits(LED_PIN);
    g_led_state = 0;
}

static inline void LED_Toggle(void)
{
    if (g_led_state)
        LED_Off();
    else
        LED_On();
}

/* ================== 初始化 ================== */
void LED_Init(void)
{
    GPIOA_ModeCfg(LED_PIN, GPIO_ModeOut_PP_5mA);
    LED_Off();
}

/* ================== 设置模式 ================== */
void LED_SetMode(led_mode_t mode)
{
    g_led_mode = mode;
    g_led_t0 = g_ms;
    g_step = 0;

    if (mode == LED_ON)  LED_On();
    if (mode == LED_OFF) LED_Off();
}

/* ================== 花样任务（核心） ================== */
void LED_Task(void)
{
    uint32_t now = g_ms;

    switch (g_led_mode)
    {
        case LED_OFF:
        case LED_ON:
            break;

        /* ---------- 1Hz 闪烁 ---------- */
        case LED_BLINK_1HZ:
            if (now - g_led_t0 >= 500)
            {
                g_led_t0 = now;
                LED_Toggle();
            }
            break;

        /* ---------- 2Hz 闪烁 ---------- */
        case LED_BLINK_2HZ:
            if (now - g_led_t0 >= 250)
            {
                g_led_t0 = now;
                LED_Toggle();
            }
            break;

        /* ---------- 快闪 ---------- */
        case LED_BLINK_FAST:
            if (now - g_led_t0 >= 100)
            {
                g_led_t0 = now;
                LED_Toggle();
            }
            break;

        /* ---------- 双闪 ---------- */
        case LED_DOUBLE_BLINK:
            switch (g_step)
            {
                case 0: LED_On();  g_led_t0 = now; g_step = 1; break;
                case 1: if (now - g_led_t0 >= 100) { LED_Off(); g_led_t0 = now; g_step = 2; } break;
                case 2: if (now - g_led_t0 >= 100) { LED_On();  g_led_t0 = now; g_step = 3; } break;
                case 3: if (now - g_led_t0 >= 100) { LED_Off(); g_led_t0 = now; g_step = 4; } break;
                case 4: if (now - g_led_t0 >= 800) { g_step = 0; } break;
            }
            break;

        /* ---------- 心跳灯 ---------- */
        case LED_HEARTBEAT:
            switch (g_step)
            {
                case 0: LED_On();  g_led_t0 = now; g_step = 1; break;
                case 1: if (now - g_led_t0 >= 80)  { LED_Off(); g_led_t0 = now; g_step = 2; } break;
                case 2: if (now - g_led_t0 >= 80)  { LED_On();  g_led_t0 = now; g_step = 3; } break;
                case 3: if (now - g_led_t0 >= 80)  { LED_Off(); g_led_t0 = now; g_step = 4; } break;
                case 4: if (now - g_led_t0 >= 800) { g_step = 0; } break;
            }
            break;

        /* ---------- 呼吸灯（伪） ---------- */
        case LED_BREATH:
            if (now - g_led_t0 >= 3000)
            {
                g_led_t0 = now;
                LED_Toggle();  // PA14 不是 PWM，只能伪呼吸
            }
            break;

        default:
            break;
    }
}
