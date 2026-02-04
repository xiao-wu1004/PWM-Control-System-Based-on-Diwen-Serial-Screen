#include "../Inc/app_task.h"

#include "../Inc/drv_dwin.h"
#include "../Inc/../Inc/drv_touch.h"
#include "../Inc/../Inc/drv_pwm.h"

void App_Task(void)
{
    /* 1) 及时处理：从 ring 取数据并解析（屏幕改值会立刻进这里） */
    DWIN_RX_FromRingAndApply();

    Touch_Task();

    /* 2) PWM 更新（参数改变后立刻生效） */
    if (g_pwm_dirty)
    {
        PWM_UpdateNow();
        g_pwm_dirty = 0;
    }

    /* 3) clamp 回写（非阻塞 + 限频，不影响接收及时性） */
    DWIN_FlushIfNeeded();
}
