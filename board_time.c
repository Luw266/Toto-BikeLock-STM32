#include "stm32f4xx_hal.h"
#include "SysTick.h"

/* HAL 启动和更新系统时钟时都会重新配置 TIM6。 */
HAL_StatusTypeDef HAL_InitTick(uint32_t priority)
{
    if (priority >= (1U << __NVIC_PRIO_BITS)) {
        return HAL_ERROR;
    }

    uint32_t timer_clock = HAL_RCC_GetPCLK1Freq();
    if ((RCC->CFGR & RCC_CFGR_PPRE1_2) != 0U) {
        timer_clock *= 2U;
    }

    __HAL_RCC_TIM6_CLK_ENABLE();
    TIM6->CR1 = 0;
    TIM6->DIER = 0;
    TIM6->PSC = timer_clock / 1000000U - 1U;
    TIM6->ARR = 1000U * (uint32_t)uwTickFreq - 1U;
    TIM6->EGR = TIM_EGR_UG;
    TIM6->SR = 0;
    HAL_NVIC_ClearPendingIRQ(TIM6_DAC_IRQn);
    HAL_NVIC_SetPriority(TIM6_DAC_IRQn, priority, 0);
    uwTickPrio = priority;
    HAL_NVIC_EnableIRQ(TIM6_DAC_IRQn);
    TIM6->DIER = TIM_DIER_UIE;
    TIM6->CR1 = TIM_CR1_CEN;
    return HAL_OK;
}

void TIM6_DAC_IRQHandler(void)
{
    if ((TIM6->SR & TIM_SR_UIF) != 0U) {
        TIM6->SR = 0;
        HAL_IncTick();
    }
}

void HAL_SuspendTick(void)
{
    TIM6->DIER &= ~TIM_DIER_UIE;
}

void HAL_ResumeTick(void)
{
    TIM6->SR = 0;
    TIM6->DIER |= TIM_DIER_UIE;
}

void delay_ms(u16 ms)
{
    HAL_Delay(ms);
}

/* 保留旧触摸驱动的延时接口，微秒延时改用内核周期计数器。 */
void delay_us(u32 us)
{
    uint32_t cycles = us * (SystemCoreClock / 1000000U);
    uint32_t start = DWT->CYCCNT;
    while (DWT->CYCCNT - start < cycles) {
    }
}
