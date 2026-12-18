#include "wifi_rx.h"
#include <string.h>

/* USART3_RX 对应 DMA1 Stream1 Channel4。缓冲区必须位于 DMA 可访问的 SRAM。 */
#define MASK (WIFI_RX_SIZE - 1U)
_Static_assert((WIFI_RX_SIZE & MASK)==0,"接收缓冲区长度须为 2 的幂");
static uint8_t ring[WIFI_RX_SIZE] __attribute__((aligned(4)));
static DMA_HandleTypeDef dma;
static UART_HandleTypeDef *port;
static TaskHandle_t volatile reader;
static volatile uint32_t produced;
static uint32_t consumed;
static volatile bool fault;
volatile WifiRxStats wifi_rx_stats;

/* 两路中断使用相同抢占优先级。读取实时位置可避免迟到的半满通知重复计数。 */
static void capture(void)
{
    uint32_t pos=(WIFI_RX_SIZE-__HAL_DMA_GET_COUNTER(&dma))&MASK;
    uint32_t delta=(pos-produced)&MASK;
    produced+=delta;
    wifi_rx_stats.bytes+=delta;
}

static void wake_isr(void)
{
    BaseType_t wake=pdFALSE;
    vTaskNotifyGiveFromISR(reader,&wake);
    portYIELD_FROM_ISR(wake);
}

void DMA1_Stream1_IRQHandler(void)
{
    HAL_DMA_IRQHandler(&dma);
}

void HAL_UARTEx_RxEventCallback(UART_HandleTypeDef *uart,uint16_t size)
{
    (void)size;
    if(uart!=port)return;
    capture();
    wake_isr();
}

void HAL_UART_ErrorCallback(UART_HandleTypeDef *uart)
{
    if(uart!=port)return;
    wifi_rx_stats.lastError=HAL_UART_GetError(uart);
    wifi_rx_stats.errors++;
    fault=true;
    wake_isr();
}

void WifiRxWake(void)
{
    if(reader)xTaskNotifyGive(reader);
}

void WifiRxWait(TickType_t ticks)
{
    (void)ulTaskNotifyTake(pdTRUE,ticks);
}

/* 只由联网任务调用。发生异常时先停止两路中断，再重置 DMA 和串口接收状态。 */
bool WifiRxStart(UART_HandleTypeDef *uart)
{
    bool restarting=port!=NULL;
    reader=xTaskGetCurrentTaskHandle();
    port=uart;
    __HAL_RCC_DMA1_CLK_ENABLE();
    HAL_NVIC_DisableIRQ(USART3_IRQn);
    HAL_NVIC_DisableIRQ(DMA1_Stream1_IRQn);
    if(restarting) {
        if(HAL_UART_AbortReceive(port)!=HAL_OK)goto fail;
        /* 硬件可能已清除 DMAR，但 HAL 还记录着一次传输。 */
        if(dma.State==HAL_DMA_STATE_BUSY && HAL_DMA_Abort(&dma)!=HAL_OK)goto fail;
    }
    dma.Instance=DMA1_Stream1;
    if(HAL_DMA_DeInit(&dma)!=HAL_OK)goto fail;
    dma.Init=(DMA_InitTypeDef){
        .Channel=DMA_CHANNEL_4,.Direction=DMA_PERIPH_TO_MEMORY,
        .PeriphInc=DMA_PINC_DISABLE,.MemInc=DMA_MINC_ENABLE,
        .PeriphDataAlignment=DMA_PDATAALIGN_BYTE,.MemDataAlignment=DMA_MDATAALIGN_BYTE,
        .Mode=DMA_CIRCULAR,.Priority=DMA_PRIORITY_HIGH,.FIFOMode=DMA_FIFOMODE_DISABLE
    };
    if(HAL_DMA_Init(&dma)!=HAL_OK)goto fail;
    __HAL_LINKDMA(port,hdmarx,dma);
    __HAL_UART_CLEAR_OREFLAG(port);
    HAL_NVIC_ClearPendingIRQ(DMA1_Stream1_IRQn);
    HAL_NVIC_ClearPendingIRQ(USART3_IRQn);
    HAL_NVIC_SetPriority(DMA1_Stream1_IRQn,6,0);
    HAL_NVIC_SetPriority(USART3_IRQn,6,0);
    produced=consumed=0;
    fault=false;
    if(HAL_UARTEx_ReceiveToIdle_DMA(port,ring,WIFI_RX_SIZE)!=HAL_OK)goto fail;
    HAL_NVIC_EnableIRQ(DMA1_Stream1_IRQn);
    HAL_NVIC_EnableIRQ(USART3_IRQn);
    if(restarting)wifi_rx_stats.restarts++;
    return true;
fail:
    fault=true;
    wifi_rx_stats.startFailures++;
    return false;
}

static uint32_t pending(void)
{
    taskENTER_CRITICAL();
    capture();
    uint32_t n=produced-consumed;
    taskEXIT_CRITICAL();
    if(n>wifi_rx_stats.peak)wifi_rx_stats.peak=n;
    return n;
}

/* 复制时允许中断。复制后再次核对生产位置，被覆盖的数据不得交给指令解析器。 */
int WifiRxRead(uint8_t *out,unsigned capacity)
{
    if(fault||!(USART3->CR3&USART_CR3_DMAR)||!(DMA1_Stream1->CR&DMA_SxCR_EN))return -1;
    unsigned n=pending();
    if(n>=WIFI_RX_SIZE)goto overrun;
    if(!n)return 0;
    if(n>capacity)n=capacity;
    unsigned pos=consumed&MASK;
    unsigned first=WIFI_RX_SIZE-pos;
    if(first>n)first=n;
    __DMB();
    memcpy(out,ring+pos,first);
    if(n>first)memcpy(out+first,ring,n-first);
    __DMB();
    if(pending()>=WIFI_RX_SIZE)goto overrun;
    if(fault)return -1;
    consumed+=n;
    return (int)n;
overrun:
    wifi_rx_stats.overruns++;
    return -1;
}
