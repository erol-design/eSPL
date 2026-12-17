/* SPDX-License-Identifier: MIT */
/* ADC_TimerTrigger: TIM3 starts one conversion of PA0 (Arduino A0) every millisecond through
 * its TRGO output; each conversion is oversampled 4x in hardware; DMA1 channel 1 fills a
 * 1000-sample circular buffer (1 s). The DMA half-transfer and transfer-complete interrupts hand
 * each finished 500-sample half (0.5 s) to the main loop, which prints min / mean / max while the
 * DMA fills the other half (double buffering).
 *
 * Timing: TIM3 clock 16 MHz, PSC 15 -> 1 MHz, ARR 999 -> update (TRGO) at 1 kHz. ADC clock
 * PCLK / 2 = 8 MHz, 4 x (39.5 + 12.5) = 208 cycles = 26 us per trigger, far below 1 ms.
 * Oversampling: ratio 4x, shift 2 -> 12-bit average of 4 conversions.
 *
 * Shows: hardware trigger = EXTSEL TRG3 (TIM3_TRGO) + rising edge; the trigger
 * source is the caller's (TIM_SetMasterTrigger with the timer stopped); TIM_GenerateUpdate before
 * ADC_Start so its TRGO pulse does not start a conversion; ADC_Start only arms the ADC, TIM_Enable
 * starts the sampling; DMA_Interrupts HT + TC + TE and the handler clearing the flags it handled
 * (caller duty); a half that is not consumed before the next one completes stops the program
 * (Ex_Fatal) instead of silently dropping data. */
#include "ex_board.h"

#define DMAMUX_REQ_ADC 5U  /* RM0444 Table 55: ADC request */
#define ADC_EXTSEL_TIM3 3U /* RM0444 ADC external triggers: TRG3 = TIM3_TRGO */
#define HALF 500U
#define DMA_FLAG_TC 0x2U
#define DMA_FLAG_HT 0x4U
#define DMA_FLAG_TE 0x8U

typedef struct
{
    uint16_t min;
    uint16_t max;
    uint32_t sum;
} BlockStats;

static volatile uint16_t g_buf[2U * HALF];
static volatile BlockStats g_stats;
static volatile uint8_t g_ready;
static volatile uint32_t g_blocks;

void DMA1_Channel1_IRQHandler(void);

static void Analyse(uint32_t first)
{
    uint16_t lo = 0xFFFFU;
    uint16_t hi = 0U;
    uint32_t sum = 0U;
    uint32_t i;

    if (g_ready != 0U)
    {
        Ex_Fatal(SPL_ERR_STATE, (uint32_t)__LINE__); /* main loop too slow: block lost */
    }
    for (i = first; i < (first + HALF); i++)
    {
        uint16_t v = g_buf[i];

        lo = (v < lo) ? v : lo;
        hi = (v > hi) ? v : hi;
        sum += (uint32_t)v;
    }
    g_stats.min = lo;
    g_stats.max = hi;
    g_stats.sum = sum;
    g_blocks++;
    g_ready = 1U;
}

void DMA1_Channel1_IRQHandler(void)
{
    uint8_t flags = 0U;

    EX_CHECK(DMA_Flags(DMA1_Channel1, &flags));
    if ((flags & DMA_FLAG_TE) != 0U)
    {
        Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__);
    }
    if ((flags & DMA_FLAG_HT) != 0U)
    {
        EX_CHECK(DMA_ClearFlags(DMA1_Channel1, DMA_FLAG_HT));
        Analyse(0U); /* first half complete, DMA now fills the second */
    }
    if ((flags & DMA_FLAG_TC) != 0U)
    {
        EX_CHECK(DMA_ClearFlags(DMA1_Channel1, DMA_FLAG_TC));
        Analyse(HALF);
    }
}

static void TimerInit(void)
{
    TIM_BaseInitTypeDef base;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_TIM3));
    base.prescaler = 15U;
    base.period = 999U;
    base.auto_reload_preload = 0U;
    EX_CHECK(TIM_BaseInit(TIM3, &base));
    EX_CHECK(TIM_SetMasterTrigger(TIM3, (uint32_t)TIM_TRGO_UPDATE));
    EX_CHECK(TIM_GenerateUpdate(TIM3)); /* loads PSC; its TRGO comes before the ADC is armed */
    EX_CHECK(TIM_ClearUpdate(TIM3));
}

static void DmaInit(void)
{
    DMA_InitTypeDef cfg;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DMA1));
    cfg.peripheral_address = (uint32_t)&ADC1->DR;
    cfg.memory_address = (uint32_t)&g_buf[0];
    cfg.direction = 0U;
    cfg.count = (uint16_t)(2U * HALF);
    cfg.peripheral_width = 1U;
    cfg.memory_width = 1U;
    cfg.peripheral_increment = 0U;
    cfg.memory_increment = 1U;
    cfg.circular = 1U;
    cfg.priority = 2U;
    EX_CHECK(DMA_Init(DMA1_Channel1, &cfg));
    EX_CHECK(DMAMUX_SetRequest(DMA1_Channel1, DMAMUX_REQ_ADC));
    EX_CHECK(DMA_Interrupts(DMA1_Channel1, 0x7U)); /* TC | HT | TE; flags are clear after init */
    EX_CHECK(NVIC_SetIrqPriority(DMA1_Channel1_IRQn, 1U));
    EX_CHECK(NVIC_ClearPending(DMA1_Channel1_IRQn)); /* NVIC_Enable caller duty */
    EX_CHECK(NVIC_Enable(DMA1_Channel1_IRQn));
    EX_CHECK(DMA_Enable(DMA1_Channel1, 1U));
}

static void AdcInit(void)
{
    GPIO_InitTypeDef pin;
    ADC_RegularConfigTypeDef reg = {0};
    ADC_ChannelConfigTypeDef ch = {0};
    ADC_OversamplingTypeDef ovs = {0};
    uint8_t flag = 0U;

    EX_CHECK(RCC_GpioClockEnable(GPIOA));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << 0U;
    pin.mode = (uint32_t)GPIO_MODE_ANALOG;
    EX_CHECK(GPIO_Init(GPIOA, &pin));

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_ADC));
    EX_CHECK(ADC_CommonClockConfig(ADC1, ADC_CLOCK_SYNC_DIV2, 0U));
    EX_CHECK(ADC_PowerRegulator(ADC1));
    Ex_DelayMs(1U); /* tADCVREG_STUP 20 us max */
    EX_CHECK(ADC_StartCalibration(ADC1));
    EX_WAIT_FLAG(ADC_CalibrationDone(ADC1, &flag), flag, 10U);

    reg.resolution = ADC_RES_12BIT;
    reg.align = ADC_ALIGN_RIGHT;
    reg.continuous = 0U; /* one oversampled conversion per trigger */
    reg.ext_sel = ADC_EXTSEL_TIM3;
    reg.ext_edge = ADC_EDGE_RISING;
    reg.overrun_overwrite = 0U;
    EX_CHECK(ADC_RegularConfig(ADC1, &reg));
    ovs.enable = 1U;
    ovs.ratio = 1U; /* code 1 = 4x */
    ovs.shift = 2U;
    ovs.triggered = 0U; /* all 4 conversions on one trigger */
    EX_CHECK(ADC_OversamplingConfig(ADC1, &ovs));
    ch.mode = ADC_SEQ_FORWARD;
    ch.mask = 1UL << 0U;
    EX_WAIT(ADC_ChannelConfig(ADC1, &ch), 10U);
    EX_WAIT_FLAG(ADC_ChannelConfigReady(ADC1, &flag), flag, 10U);
    EX_CHECK(ADC_SamplingConfig(ADC1, 5U, 5U, 0U)); /* 39.5 cycles */
    EX_CHECK(ADC_EnableDma(ADC1, 1U));

    EX_CHECK(ADC_Enable(ADC1));
    EX_WAIT_FLAG(ADC_Ready(ADC1, &flag), flag, 10U);
}

int main(void)
{
    const uint32_t vref_mv = 3300U; /* nominal VDDA of the board; Basic/ex_adc.c measures it */

    Ex_Init();
    Ex_Print("\r\nADC_TimerTrigger: PA0 at 1 kHz (TIM3 TRGO), 4x oversampling, DMA halves\r\n");
    TimerInit();
    DmaInit();
    AdcInit();
    EX_CHECK(ADC_Start(ADC1));      /* arms the hardware trigger, converts nothing yet */
    EX_CHECK(TIM_Enable(TIM3, 1U)); /* first TRGO 1 ms later */

    for (;;)
    {
        if (g_ready != 0U)
        {
            uint16_t lo = g_stats.min;
            uint16_t hi = g_stats.max;
            uint32_t mean = g_stats.sum / HALF;
            uint32_t n = g_blocks;

            g_ready = 0U; /* the snapshot is taken: the ISR may fill in the next block */
            Ex_Print("block ");
            Ex_PrintU32(n);
            Ex_Print(": min ");
            Ex_PrintU32(((uint32_t)lo * vref_mv) / 4095U);
            Ex_Print(" mean ");
            Ex_PrintU32((mean * vref_mv) / 4095U);
            Ex_Print(" max ");
            Ex_PrintU32(((uint32_t)hi * vref_mv) / 4095U);
            Ex_Print(" mV (500 samples)\r\n");
            Ex_LedToggle();
        }
        __WFI();
    }
}
