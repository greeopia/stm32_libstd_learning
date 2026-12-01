#include "stm32f10x.h"
#include "motor.h"

#define MOTOR_PWM_COUNTS       1000u
#define MOTOR_PWM_MAX          999u
#define MOTOR_ADC_SAMPLES      20u
#define MOTOR_START_DELAY_MS   2000u
#define MOTOR_RAMP_MS          4000u

typedef enum {
    MOTOR_IDLE,
    MOTOR_SAMPLING,
    MOTOR_START_DELAY,
    MOTOR_RUNNING,
    MOTOR_FINISHED
} motor_state_t;

static motor_state_t motor_state;
static uint32_t adc_sum;
static uint8_t adc_count;
static uint32_t last_sample_ms;
static uint32_t phase_start_ms;
static uint32_t stop_after_ms;
static uint16_t last_output;

static void motor_write_pwm(uint16_t output)
{
    uint16_t compare1;
    uint16_t compare2;

    if (output > MOTOR_PWM_MAX) {
        output = MOTOR_PWM_MAX;
    }
    if (output == last_output) {
        return;
    }

    /* 原固件为 PWM2；改为 PWM1 后取互补比较值，保留方向和驱动比例。
       运行：IN2 常高，IN1 的低电平时间为 output/1000 个周期。
       停止：两路 CCR 都为 1，对应原固件两路 CCR 都为 999。
       周期内脉冲位置改变，不是逐边沿复刻原固件。 */
    if (output != 0u) {
        compare1 = 1000;
        compare2 = 1000 - output;
    } else {
        compare1 = 1000 - MOTOR_PWM_MAX;
        compare2 = compare1;
    }

    /* 两个 CCR 使用预装载；写完这一对值后才允许更新事件，
       避免周期边界只装入其中一个新值，短暂形成反向驱动。 */
    TIM_UpdateDisableConfig(TIM2, ENABLE);
    TIM_SetCompare1(TIM2, compare1);
    TIM_SetCompare2(TIM2, compare2);
    TIM_UpdateDisableConfig(TIM2, DISABLE);
    last_output = output;
}

static void motor_adc_init(void)
{
    GPIO_InitTypeDef gpio;
    ADC_InitTypeDef adc;

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOB | RCC_APB2Periph_ADC1, ENABLE);
    RCC_ADCCLKConfig(RCC_PCLK2_Div6);

    GPIO_StructInit(&gpio);
    gpio.GPIO_Pin = GPIO_Pin_1;
    gpio.GPIO_Mode = GPIO_Mode_AIN;
    GPIO_Init(GPIOB, &gpio);

    ADC_StructInit(&adc);
    adc.ADC_ContinuousConvMode = ENABLE;
    /* StructInit 默认 TIM1_CC1；软件启动必须选 EXTSEL=111，否则采样会等不到 EOC。 */
    adc.ADC_ExternalTrigConv = ADC_ExternalTrigConv_None;
    ADC_Init(ADC1, &adc);
    ADC_RegularChannelConfig(ADC1, ADC_Channel_9, 1, ADC_SampleTime_239Cycles5);
    ADC_Cmd(ADC1, ENABLE);
    ADC_ResetCalibration(ADC1);
    while (ADC_GetResetCalibrationStatus(ADC1) != RESET) {
    }
    ADC_StartCalibration(ADC1);
    while (ADC_GetCalibrationStatus(ADC1) != RESET) {
    }
    ADC_SoftwareStartConvCmd(ADC1, ENABLE);
}

void motor_init(void)
{
    GPIO_InitTypeDef gpio;
    TIM_TimeBaseInitTypeDef time_base;
    TIM_OCInitTypeDef output_compare;
    RCC_ClocksTypeDef clocks;
    uint32_t timer_clock;

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA, ENABLE);
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_TIM2, ENABLE);
    TIM_DeInit(TIM2);

    RCC_GetClocksFreq(&clocks);
    timer_clock = clocks.PCLK1_Frequency;
    if (clocks.PCLK1_Frequency != clocks.HCLK_Frequency) {
        timer_clock *= 2u;
    }

    TIM_InternalClockConfig(TIM2);
    TIM_TimeBaseStructInit(&time_base);
    /* 计数频率 1 MHz，周期 1000 次；TIM2 时钟为 72 MHz 时 PSC=71。 */
    time_base.TIM_Prescaler = (uint16_t)(timer_clock / 1000000u - 1u);
    time_base.TIM_Period = 1000 - 1u;
    TIM_TimeBaseInit(TIM2, &time_base);

    TIM_OCStructInit(&output_compare);
    output_compare.TIM_OCMode = TIM_OCMode_PWM1;
    output_compare.TIM_OCPolarity = TIM_OCPolarity_High;
    output_compare.TIM_OutputState = TIM_OutputState_Enable;
    output_compare.TIM_Pulse = 1000 - MOTOR_PWM_MAX;
    TIM_OC1Init(TIM2, &output_compare);
    TIM_OC2Init(TIM2, &output_compare);
    TIM_OC1PreloadConfig(TIM2, TIM_OCPreload_Enable);
    TIM_OC2PreloadConfig(TIM2, TIM_OCPreload_Enable);
    TIM_ARRPreloadConfig(TIM2, ENABLE);
    TIM_GenerateEvent(TIM2, TIM_EventSource_Update);

    /* 定时器先配置成两路相同的停止波形，再交给复用引脚输出。 */
    GPIO_StructInit(&gpio);
    gpio.GPIO_Pin = GPIO_Pin_0 | GPIO_Pin_1;
    gpio.GPIO_Mode = GPIO_Mode_AF_PP;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOA, &gpio);
    TIM_Cmd(TIM2, ENABLE);

    motor_state = MOTOR_IDLE;
    last_output = 0u;
    stop_after_ms = 0u;
    motor_adc_init();
}

void motor_stop(void)
{
    motor_write_pwm(0u);
    motor_state = MOTOR_FINISHED;
}

uint32_t motor_get_runtime_ms(void)
{
    return stop_after_ms;
}

void motor_task(uint32_t now_ms, uint8_t run_requested)
{
    uint32_t average;
    uint32_t sensor_value;
    uint32_t elapsed;
    uint16_t output;

    if (run_requested == 0u) {
        motor_write_pwm(0u);
        motor_state = MOTOR_IDLE;
        return;
    }

    switch (motor_state) {
    case MOTOR_IDLE:
        adc_sum = 0u;
        adc_count = 0u;
        stop_after_ms = 0u;
        last_sample_ms = now_ms;
        motor_state = MOTOR_SAMPLING;
        break;

    case MOTOR_SAMPLING:
        if ((uint32_t)(now_ms - last_sample_ms) < 1u ||
            ADC_GetFlagStatus(ADC1, ADC_FLAG_EOC) == RESET) {
            break;
        }
        last_sample_ms = now_ms;
        adc_sum += ADC_GetConversionValue(ADC1);
        ++adc_count;
        if (adc_count < MOTOR_ADC_SAMPLES) {
            break;
        }

        /* 保留原固件的无符号换算及 >5000 分支，不擅自解释物理量。 */
        average = adc_sum / MOTOR_ADC_SAMPLES;
        if (average >= 4095u) {
            sensor_value = 0u;
        } else {
            sensor_value = 5000u - (1000u * average) / (4095u - average);
        }
        if (sensor_value > 5000u) {
            stop_after_ms = 639015u;
        } else {
            stop_after_ms = 10000u + (sensor_value * 590000u) / 5000u;
        }
        phase_start_ms = now_ms;
        motor_state = MOTOR_START_DELAY;
        break;

    case MOTOR_START_DELAY:
        if ((uint32_t)(now_ms - phase_start_ms) >= MOTOR_START_DELAY_MS) {
            phase_start_ms = now_ms;
            motor_state = MOTOR_RUNNING;
        }
        break;

    case MOTOR_RUNNING:
        elapsed = (uint32_t)(now_ms - phase_start_ms);
        /* 先判断停止，不照搬原固件每轮先驱动、再覆盖成停止的顺序。 */
        if (elapsed > stop_after_ms) {
            motor_stop();
            break;
        }
        output = elapsed < MOTOR_RAMP_MS
                     ? (uint16_t)((elapsed * MOTOR_PWM_MAX) / MOTOR_RAMP_MS)
                     : MOTOR_PWM_MAX;
        motor_write_pwm(output);
        break;

    case MOTOR_FINISHED:
        /* 自锁开关保持闭合时不重复启动；断开后由 MOTOR_IDLE 重新采样。 */
        break;
    }
}
