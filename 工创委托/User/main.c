// 要求电动车必须避开“太阳”天体（Φ912mm）（电动车的投影应在“太阳”天体外）和必须经过“土星”（电动车的投影应覆盖红色圆且 led 灯亮，离开灯灭）
// 点位标记：按最新确认，每次成功读到点位数据都由 PA8 亮灯一次。

#include "stm32f10x.h"                  // Device header
#include "motor.h"
#include "open.h"
#include "stm32f10x_it.h"
#include "RFID.h"
#include "sound.h"

int main(void)
{
    SystemCoreClockUpdate();
    NVIC_PriorityGroupConfig(NVIC_PriorityGroup_2);
    motor_init();
    openkey_init();

    if (SysTick_Config(SystemCoreClock / 1000u) != 0u) {
        motor_stop();
        while (1) {
        }
    }

    ReadCardInit();
    Beer_init();
    Sound_Init(get_tick_ms());
    RFID_AppInit(get_tick_ms());

    while (1) {
        uint32_t now = get_tick_ms();
        motor_task(now, openkey_get_run());
//        motor_task(now, 1);
        RFID_Task(now);
        Sound_Task(now);
        // __WFI(); // 低功耗是吗
    }
}
