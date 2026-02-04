#pragma once
#include <stdint.h>

extern volatile uint8_t g_laserpwr_sw;  // VP 0x0420
extern volatile uint8_t g_redlight_sw;  // VP 0x0410

void GPIO_SwitchOut_Init(void);
void Apply_SwitchPins_AndPrint(void);
