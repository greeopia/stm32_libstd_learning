#include "stm32f10x.h"                  // Device header
#include "key.h"
#include "frame.h"
#include "Delay.h"
#include "OLED.h"
#include "stdbool.h"

/*
三个界面按DATA→PARA→RECD→DATA的顺序切换，每按一次B4进入下一界面，可循环往复。
（一）DATA界面
B1、B2按键无效。
B3用于切换电压单位：按下后由V切换为mV，A、B、D三行同时切换（如3.12V显示为3120mV）；再次按下由mV切换回V，可重复切换。
按下B4切换到PARA界面。每次进入DATA界面时，电压单位默认为V。
（二）PARA界面
每次进入该界面时默认选中H。按下B1使H增加0.1V，按下B2使H减小0.1V；
按下B3向下移动选中D阈值，此时按下B1使D阈值增加0.1V，按下B2使D阈值减小0.1V；
再次按下B3向上移动选中H，可重复切换。
（三）RECD界面
B1、B2按键无效。长按B3达到2s后松开，将NA、NB、ND全部清零；
按住不足2s即松开则不执行清零。

*/

void keys_init(){
	RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOB | RCC_APB2Periph_AFIO, ENABLE);
	
	GPIO_InitTypeDef GPIO_InitStruct;
	GPIO_InitStruct.GPIO_Mode = GPIO_Mode_IPD;
	GPIO_InitStruct.GPIO_Pin = GPIO_Pin_12 | GPIO_Pin_13 | GPIO_Pin_14 | GPIO_Pin_15;
	GPIO_InitStruct.GPIO_Speed = GPIO_Speed_50MHz;
	GPIO_Init(GPIOB, &GPIO_InitStruct);
	
	
	
//	GPIO_EXTILineConfig(GPIO_PortSourceGPIOB, GPIO_PinSource12);
//	GPIO_EXTILineConfig(GPIO_PortSourceGPIOB, GPIO_PinSource13);
//	GPIO_EXTILineConfig(GPIO_PortSourceGPIOB, GPIO_PinSource14);
//	GPIO_EXTILineConfig(GPIO_PortSourceGPIOB, GPIO_PinSource15);
//	
//	EXTI_InitTypeDef EXTI_InitStruct;
//	EXTI_InitStruct.EXTI_Line = EXTI_Line12 | EXTI_Line13 | EXTI_Line14 | EXTI_Line15;
//	EXTI_InitStruct.EXTI_LineCmd = ENABLE;
//	EXTI_InitStruct.EXTI_Mode = EXTI_Mode_Interrupt;
//	EXTI_InitStruct.EXTI_Trigger = EXTI_Trigger_Rising;
//	EXTI_Init(&EXTI_InitStruct);	
//	
//	NVIC_InitTypeDef NVIC_InitStruct;
//	NVIC_InitStruct.NVIC_IRQChannel = EXTI15_10_IRQn;
//	NVIC_InitStruct.NVIC_IRQChannelCmd = ENABLE;
//	NVIC_InitStruct.NVIC_IRQChannelPreemptionPriority = 1;
//	NVIC_InitStruct.NVIC_IRQChannelSubPriority = 1;
//	NVIC_Init(&NVIC_InitStruct);	
}

//void EXTI15_10_IRQHandler() { // 比较重要，B1 B2 B3 B4
//	
//}
extern Frame frame;
int NA, NB, NC;
float H, D;
extern float Va, Vb;

bool PARA_H_CHOSED = 1, DATA_IS_VOLTAGE = 1;

void key_update() {
	if (GPIO_ReadInputDataBit(GPIOB, GPIO_Pin_15) == Bit_SET) { // B4
		Delay_ms(10);
		while (GPIO_ReadInputDataBit(GPIOB, GPIO_Pin_15) == Bit_SET);
		Delay_ms(10);
		
		OLED_Clear();
		++frame;
		frame %= 3;
		
		PARA_H_CHOSED = 1;
		DATA_IS_VOLTAGE = 1;
	}
	if (GPIO_ReadInputDataBit(GPIOB, GPIO_Pin_14) == Bit_SET) { // B3 有点复杂
		Delay_ms(10);
		if (GPIO_ReadInputDataBit(GPIOB, GPIO_Pin_14) == Bit_SET) {
		
			static uint32_t last = 0;

			switch (frame) {
				case DATA : {
					if (DATA_IS_VOLTAGE) {
						// ...怎么显示浮点数...
						OLED_ShowString(2, 3, ""); // A
						OLED_ShowString(3, 3, ""); // B
						OLED_ShowString(4, 3, ""); // D
					}
					else { //mV
						OLED_ShowString(2, 3, ""); // A
						OLED_ShowString(3, 3, ""); // B
						OLED_ShowString(4, 3, ""); // D
					}
					
				} break;
				case PARA : { // 666
					PARA_H_CHOSED = !PARA_H_CHOSED;
					OLED_ShowString(2, 3, ""); // H
					OLED_ShowString(2, 3, ""); // D
				} break;
				case RECD : {
					uint32_t now = GetTick();
					if (now - last > 2000) {
						NA = 0; NB = 0; NC = 0;
					}
					last = now;
				} break;
			}
		}
	}
	static float Va_last, Vb_last;
	
	if (GPIO_ReadInputDataBit(GPIOB, GPIO_Pin_12) == Bit_SET) { // B1
		Delay_ms(10);
		while (GPIO_ReadInputDataBit(GPIOB, GPIO_Pin_12) == Bit_SET);
		Delay_ms(10);
		
		
		
		if (frame == DATA || frame == RECD) return;
		
		if (frame == PARA) {
			if (PARA_H_CHOSED) {
				H += 0.1;
				if (H > 3.0f) H = 0.5f;
			}
			else {
				D += 0.1f;
				if (D > 1.5f) D = 1.0f;
			}
		}
		if (Va > H && Va_last < H) ++NA;
		if (Vb > H && Vb_last < H) ++NB;
		if (fabs(Va - Vb) > D) ++NC;
		
		Va_last = Va, Vb_last = Vb;
	}
	if (GPIO_ReadInputDataBit(GPIOB, GPIO_Pin_13) == Bit_SET) { // B2
		Delay_ms(10);
		while (GPIO_ReadInputDataBit(GPIOB, GPIO_Pin_13) == Bit_SET);
		Delay_ms(10);		
		
		if (frame == DATA || frame == RECD) return;
		
		if (frame == PARA) {
			if (PARA_H_CHOSED) {
				H -= 0.1;
				if (H < 0.5f) H = 3.0f;
			}
			else {
				D -= 0.1f;
				if (D > 1.0f) D = 1.5f;
			}
		}
		if (Va > H && Va_last < H) ++NA;
		if (Vb > H && Vb_last < H) ++NB;
		if (fabs(Va - Vb) > D) ++NC;
		
		Va_last = Va, Vb_last = Vb;		
	}	
}
