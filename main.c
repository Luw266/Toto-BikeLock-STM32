#include "App/runtime.h"
#include "Services/diagnostics.h"
#include "usart.h"
#include "lvgl.h"
#include "lv_port_disp_template.h"
#include "lv_port_indev_template.h"
#include "tftlcd.h"
#include <errno.h>
#include <stdio.h>

static void SystemClock_Config(void)
{
    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);
    RCC_OscInitTypeDef osc = {
        .OscillatorType = RCC_OSCILLATORTYPE_HSE,
        .HSEState = RCC_HSE_ON,
        .PLL = {
            .PLLState = RCC_PLL_ON, .PLLSource = RCC_PLLSOURCE_HSE,
            .PLLM = 4U, .PLLN = 100U, .PLLP = RCC_PLLP_DIV2, .PLLQ = 4U
        }
    };
    RCC_ClkInitTypeDef clocks = {
        .ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK |
                     RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2,
        .SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK,
        .AHBCLKDivider = RCC_SYSCLK_DIV1,
        .APB1CLKDivider = RCC_HCLK_DIV4,
        .APB2CLKDivider = RCC_HCLK_DIV2
    };
    if (HAL_RCC_OscConfig(&osc) != HAL_OK ||
        HAL_RCC_ClockConfig(&clocks, FLASH_LATENCY_3) != HAL_OK) {
        Error_Handler();
    }
}

int main(void)
{
    reset_flags=RCC->CSR;
    RCC->CSR|=RCC_CSR_RMVF;
    DiagnosticsInit(reset_flags);
    HAL_Init();
    SystemClock_Config();

    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;

    __HAL_RCC_GPIOE_CLK_ENABLE();
    GPIO_InitTypeDef key = {
        .Pin = GPIO_PIN_3, .Mode = GPIO_MODE_INPUT, .Pull = GPIO_PULLUP
    };
    HAL_GPIO_Init(GPIOE, &key);
    MX_USART1_UART_Init();
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("[boot] shared bike lock\r\n");

    lv_init();
    lv_port_disp_init();
    LCD_DrawFRONT_COLOR(0,0,0);
    uint16_t black=LCD_ReadPoint(0,0);
    LCD_DrawFRONT_COLOR(0,0,0xffff);
    lcd_ok=LCD_ReadPoint(0,0)!=black;
    lv_port_indev_init();
    LockInit();
    AppStart();
}

void USART1_IRQHandler(void)
{
    HAL_UART_IRQHandler(&huart1);
}

int _write(int file, char *data, int length)
{
    (void)file;
    return HAL_UART_Transmit(&huart1, (uint8_t *)data, (uint16_t)length, 100U) == HAL_OK
        ? length : -1;
}

int _read(int file, char *data, int length)
{
    /* 调试串口只输出日志，未注册标准输入。 */
    (void)file;
    (void)data;
    (void)length;
    errno = EBADF;
    return -1;
}
