#pragma once

#include "stm32f10x.h"

/* 1 = 运行，0 = 停止；在中断里写，主循环里读 */
extern volatile uint8_t openkey_run;

void openkey_init(void);
uint8_t openkey_get_run(void);
