#include "main.h"
#include "Bsp/panel.h"
#include "tftlcd.h"

/* 此板亮屏时 PB15 为低。TIM12 通道 2 产生 1 kHz 低有效占空比，
 * PB14 仍由 SPI Flash 作为普通片选，绝不切换为定时器功能。 */
void PanelInit(void)
{
    uint32_t hz=HAL_RCC_GetPCLK1Freq();
    if (RCC->CFGR & RCC_CFGR_PPRE1_2) hz*=2U;
    __HAL_RCC_TIM12_CLK_ENABLE();
    TIM12->CR1=0;
    TIM12->DIER=0;
    TIM12->PSC=hz/1000000U-1U;
    TIM12->ARR=999U;
    TIM12->CCR2=1000U;
    TIM12->CCMR1=TIM_CCMR1_OC2M_1|TIM_CCMR1_OC2M_2|TIM_CCMR1_OC2PE;
    TIM12->CCER=TIM_CCER_CC2P|TIM_CCER_CC2E;
    TIM12->EGR=TIM_EGR_UG;
    TIM12->CR1=TIM_CR1_CEN;
    GPIO_InitTypeDef pin={.Pin=GPIO_PIN_15,.Mode=GPIO_MODE_AF_PP,
        .Pull=GPIO_PULLUP,.Speed=GPIO_SPEED_FREQ_LOW,.Alternate=GPIO_AF9_TIM12};
    HAL_GPIO_Init(GPIOB,&pin);
}

/* 仅由显示任务调用，息屏保留显存，唤醒时无需再次初始化或校准。 */
void PanelBrightness(unsigned percent)
{
    static bool blank;
    if (blank && percent) LCD_WriteCmd(0x29);
    TIM12->CCR2=percent*10U;
    if (!blank && !percent) LCD_WriteCmd(0x28);
    blank=percent==0;
}

bool PanelTouched(void)
{
    return HAL_GPIO_ReadPin(GPIOB,GPIO_PIN_1)==GPIO_PIN_RESET;
}
