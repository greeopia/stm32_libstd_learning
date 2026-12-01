#include "stm32f10x.h"                  // Device header
#include "OLED.h"
#include "frame.h"
#include "key.h"
#include "ADC.h"
#include "Delay.h"
#include "LED.h"

float Va;
float Vb;

int main(){
	OLED_Init();
	keys_init();
	AD_Init();
	LED1_init();
	LED2_init();
	LED3_init();
	
	SystemCoreClockUpdate();
	SysTick_Config(7.7e7/1000);
	
	while (1) {
		key_update();
		Va = AD_Value[0] / 4095.0f * 3.3; Vb = AD_Value[1] / 4095.0f * 3.3;
		
		switch (frame) {
			case DATA:{
				OLED_ShowString(1, 1, "DATA");
				OLED_ShowString(2, 1, "A="); // Va
				OLED_ShowString(3, 1, "B="); // Vb
				OLED_ShowString(4, 1, "D="); // fabs(Va - Vb)
				
				
				
			} break;
			case PARA:{
				OLED_ShowString(1, 1, "PARA");
				OLED_ShowString(2, 1, "H="); // max volatge
				OLED_ShowString(3, 1, "D="); // fabs(Va - Vb)
				
				if (Va > H || Vb > H) OLED_ShowString(4, 1, "error");
				else if (fabs(Va - Vb) > D) OLED_ShowString(4, 1, "error");
				else OLED_ShowString(4, 1, "normal");
				/*
				超H点亮LED1，压差超D阈值点亮LED2，条件解除后熄灭；未报警时三灯全灭。
				*/
				
			} break;
			case RECD:{
				OLED_ShowString(1, 1, "RECD");
				OLED_ShowString(2, 1, "NA=");
				OLED_ShowString(3, 1, "NB=");
				OLED_ShowString(4, 1, "NC=");
				/*
				NA、NB按电压由未超过H变为超过H各计1次，ND按压差超阈值计数；报警持续期间不重复计数，
				*/
			} break;
		}
		static volatile int xx = 0, yy = 0;
		if (Va > H || Vb > H) {GPIO_WriteBit(GPIOA, GPIO_Pin_6, Bit_RESET); xx = 1;}
		else {GPIO_WriteBit(GPIOA, GPIO_Pin_6, Bit_SET); xx = 0;}
		if (fabs(Va - Vb) > D) {GPIO_WriteBit(GPIOA, GPIO_Pin_7, Bit_RESET); yy = 1;}
		else {GPIO_WriteBit(GPIOA, GPIO_Pin_7, Bit_SET); yy = 0;}
		
		if (frame == DATA && xx && yy) {
			// 2Hz
			TIM_Cmd(TIM3, ENABLE);
		} else {TIM3->CCR3 = 0; TIM_Cmd(TIM3, DISABLE); }
	}
}
