#pragma once

#include <stdint.h>

/* PA1/TIM2_CH2 -> IN1, PA0/TIM2_CH1 -> IN2; PB1 -> ADC1_CH9. */
void motor_init(void);

/* 主循环调用；now_ms 为毫秒时间戳，run_requested 来自 PB12 开关。 */
void motor_task(uint32_t now_ms, uint8_t run_requested);

/* 本次运行结束；开关先断开、再闭合才能重新启动。 */
void motor_stop(void);
uint32_t motor_get_runtime_ms(void);
