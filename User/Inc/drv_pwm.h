#pragma once
#include <stdint.h>

typedef struct
{
    uint8_t duty_default;  // 0~100
    uint8_t duty_start;    // 0~100
    uint8_t duty_end;      // 0~100
    uint16_t ramp_time_s;  // √Î
} pwm_ch_t;

extern pwm_ch_t pwm[3];
extern uint16_t pwm_freq_khz;

extern volatile uint8_t g_ramp_enable;
extern volatile uint32_t g_ramp_elapsed_ms;
extern volatile uint8_t g_pwm_dirty;

extern volatile uint8_t g_laser_en[3];

void PWM_Init(void);
void PWM_SetFreq_kHz(uint16_t khz);
void PWM_UpdateNow(void);
