#include "stm32f10x.h"
#include "open.h"

volatile uint8_t openkey_run = 0;

void openkey_init(void)
{
    GPIO_InitTypeDef GPIO_InitStruct;
    EXTI_InitTypeDef EXTI_InitStruct;
    NVIC_InitTypeDef NVIC_InitStruct;

    /* PB12 和 AFIO 都挂在 APB2 上 */
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOB | RCC_APB2Periph_AFIO, ENABLE);

    /* 三线开关信号线：PB12
       常开自锁开关断开时信号线悬空，用下拉输入保证平时稳定读 0 */
    GPIO_InitStruct.GPIO_Pin   = GPIO_Pin_12;
    GPIO_InitStruct.GPIO_Mode  = GPIO_Mode_IPD;
    GPIO_InitStruct.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOB, &GPIO_InitStruct);

    /* PB12 -> EXTI12 */
    GPIO_EXTILineConfig(GPIO_PortSourceGPIOB, GPIO_PinSource12);

    EXTI_InitStruct.EXTI_Line    = EXTI_Line12;
    EXTI_InitStruct.EXTI_Mode    = EXTI_Mode_Interrupt;
    EXTI_InitStruct.EXTI_Trigger = EXTI_Trigger_Rising_Falling;  /* 开和关都进中断 */
    EXTI_InitStruct.EXTI_LineCmd = ENABLE;
    EXTI_Init(&EXTI_InitStruct);

    /* PB10~PB15 的 EXTI 共用一个中断通道 EXTI15_10_IRQn */
    NVIC_InitStruct.NVIC_IRQChannel = EXTI15_10_IRQn;
    NVIC_InitStruct.NVIC_IRQChannelPreemptionPriority = 1;
    NVIC_InitStruct.NVIC_IRQChannelSubPriority         = 1;
    NVIC_InitStruct.NVIC_IRQChannelCmd = ENABLE;
    NVIC_Init(&NVIC_InitStruct);

    /* 上电时先读一次实际电平：
       防止开关本来就在闭合位置，标志位却还是 0 */
    openkey_run = GPIO_ReadInputDataBit(GPIOB, GPIO_Pin_12);

    GPIO_InitStruct.GPIO_Pin   = GPIO_Pin_8;
    GPIO_InitStruct.GPIO_Mode  = GPIO_Mode_Out_PP;
    GPIO_InitStruct.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOA, &GPIO_InitStruct);   
    GPIO_WriteBit(GPIOA, GPIO_Pin_8, Bit_SET); // 低有效LED
}

uint8_t openkey_get_run(void)
{
    return openkey_run;
}

void EXTI15_10_IRQHandler(void)
{
    if (EXTI_GetITStatus(EXTI_Line12) != RESET)
    {
        /* 标志位跟随引脚电平，而不是做翻转 */
        openkey_run = GPIO_ReadInputDataBit(GPIOB, GPIO_Pin_12);
        EXTI_ClearITPendingBit(EXTI_Line12);
    }
}
