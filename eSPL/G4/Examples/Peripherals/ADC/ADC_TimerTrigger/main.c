/* SPDX-License-Identifier: MIT */
/* ADC_TimerTrigger: TIM3 starts one conversion of PA0 (Arduino A0, ADC1_IN1) every millisecond
 * through its TRGO output; each conversion is oversampled 4x in hardware; DMA1 channel 1 fills a
 * 1000-sample circular buffer (1 s). The DMA half-transfer and transfer-complete interrupts hand
 * each finished 500-sample half (0.5 s) to the main loop, which prints min / mean / max while
 * the DMA fills the other half (double buffering).
 *
 * Timing: HCLK = PCLK1 = 16 MHz (HSI16), TIM3 clock 16 MHz, PSC 15 -> 1 MHz, ARR 999 -> update
 * (TRGO) at 1 kHz. ADC clock adc_hclk / 4 = 4 MHz, 4 x (24.5 + 12.5) = 148 cycles = 37 us per
 * trigger, far below 1 ms. Oversampling: ratio code 1 = 4x, shift 2 -> 12-bit average of 4.
 * Voltages are printed against a nominal 3300 mV (ADC_DmaScan / ADC_Temperature show how to
 * measure VREF+ with VREFINT).
 *
 * Shows: hardware trigger = EXTSEL 4 (adc_ext_trg4 = tim3_trgo, RM0440 Table 166) + rising
 * edge; the trigger source is the caller's (TIM_SetMasterTrigger with the timer stopped);
 * TIM_GenerateUpdate (loads PSC) before ADC_Start so its TRGO pulse does not start a conversion;
 * ADC_Start only arms the ADC (EXTEN != 0: OK means armed), TIM_Enable starts the sampling;
 * DMA_Interrupts HT + TC + TE after the stale flags are cleared, NVIC pending cleared before
 * NVIC_Enable (KSM-12), and the handler clearing exactly the flags it handled (on an enabled
 * channel only TC/HT/TE, never GIF: ES0431 2.3.1); a half not consumed before the next one is
 * complete stops the program (Ex_Fatal) instead of silently dropping data.
 * Errata ES0431 2.5.9: the gap between two triggers (1 ms - 37 us) stays below 1 ms, so only the
 * very first conversion after calibration / ADC_Enable may be wrong: sample 0 of block 1 is
 * excluded from the statistics. */
#include "ex_board.h"

#define DMAMUX_REQ_ADC1 5U      /* RM0440 Table 93 */
#define ADC_EXTSEL_TIM3_TRGO 4U /* RM0440 Table 166: adc_ext_trg4 */
#define CH_PA0 1U
#define SMP_24_5 3U
#define HALF 500U
#define DMA_FLAG_TC 0x2U
#define DMA_FLAG_HT 0x4U
#define DMA_FLAG_TE 0x8U
#define VREF_NOMINAL_MV 3300U

typedef struct
{
    uint16_t min;
    uint16_t max;
    uint32_t sum;
    uint32_t count;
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
    uint32_t start = first;
    uint32_t i;

    if (g_ready != 0U)
    {
        Ex_Fatal(SPL_ERR_STATE, (uint32_t)__LINE__); /* main loop too slow: block lost */
    }
    if (g_blocks == 0U)
    {
        start = first + 1U; /* ES0431 2.5.9: first conversion after calibration excluded */
    }
    for (i = start; i < (first + HALF); i++)
    {
        uint16_t v = g_buf[i];

        lo = (v < lo) ? v : lo;
        hi = (v > hi) ? v : hi;
        sum += (uint32_t)v;
    }
    g_stats.min = lo;
    g_stats.max = hi;
    g_stats.sum = sum;
    g_stats.count = (first + HALF) - start;
    g_blocks++;
    g_ready = 1U;
}

void DMA1_Channel1_IRQHandler(void)
{
    uint8_t flags = 0U;

    EX_CHECK(DMA_Flags(DMA1_Channel1, &flags));
    if ((flags & DMA_FLAG_TE) != 0U)
    {
        Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__); /* bus error: the channel is disabled by HW */
    }
    if ((flags & DMA_FLAG_HT) != 0U)
    {
        EX_CHECK(DMA_ClearFlags(DMA1_Channel1, DMA_FLAG_HT));
        Analyse(0U); /* first half complete, the DMA now fills the second */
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
    base.prescaler = 15U; /* 16 MHz / 16 = 1 MHz */
    base.period = 999U;   /* 1 MHz / 1000 = 1 kHz */
    base.auto_reload_preload = 0U;
    EX_CHECK(TIM_BaseInit(TIM3, &base));
    EX_CHECK(TIM_SetMasterTrigger(TIM3, (uint32_t)TIM_TRGO_UPDATE));
    EX_CHECK(TIM_GenerateUpdate(TIM3)); /* loads PSC; its TRGO comes before the ADC is armed */
    EX_CHECK(TIM_ClearUpdate(TIM3));
}

static void DmaInit(void)
{
    DMA_InitTypeDef cfg;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DMAMUX1));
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
    EX_CHECK(DMAMUX_SetRequest(DMA1_Channel1, DMAMUX_REQ_ADC1));
    EX_CHECK(DMA_Init(DMA1_Channel1, &cfg));
    EX_CHECK(DMA_ClearFlags(DMA1_Channel1, 0xFU)); /* channel off: GIF may be cleared too */
    EX_CHECK(DMA_Interrupts(DMA1_Channel1, 0x7U)); /* TC | HT | TE */
    EX_CHECK(NVIC_SetIrqPriority(DMA1_Channel1_IRQn, 1U, 0U));
    EX_CHECK(NVIC_ClearPending(DMA1_Channel1_IRQn)); /* KSM-12 */
    EX_CHECK(NVIC_Enable(DMA1_Channel1_IRQn));
    EX_CHECK(DMA_Enable(DMA1_Channel1, 1U));
}

static void AdcInit(void)
{
    static const uint8_t seq[1] = {CH_PA0};
    GPIO_InitTypeDef pin;
    ADC_RegularConfigTypeDef reg;
    ADC_OversamplingTypeDef ovs;
    uint8_t flag = 0U;

    EX_CHECK(RCC_GpioClockEnable(GPIOA));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << 0U;
    pin.mode = (uint32_t)GPIO_MODE_ANALOG;
    pin.pull = (uint32_t)GPIO_NO_PULL;
    EX_CHECK(GPIO_Init(GPIOA, &pin));

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_ADC12));
    EX_CHECK(ADC_CommonClockConfig(ADC1, ADC_CLOCK_SYNC_DIV4, 0U));
    EX_CHECK(ADC_PowerRegulator(ADC1));
    Ex_DelayMs(1U); /* tADCVREG_STUP 20 us max */
    EX_CHECK(ADC_StartCalibration(ADC1));
    EX_WAIT_FLAG(ADC_CalibrationDone(ADC1, &flag), flag, 10U);
    Ex_DelayMs(1U); /* >= 4 ADC clocks before ADEN */

    reg.resolution = ADC_RES_12BIT;
    reg.align = ADC_ALIGN_RIGHT;
    reg.continuous = 0U; /* one oversampled conversion per trigger */
    reg.disc_count = 0U;
    reg.ext_sel = ADC_EXTSEL_TIM3_TRGO;
    reg.ext_edge = ADC_EDGE_RISING;
    reg.overrun_overwrite = 0U;
    EX_CHECK(ADC_RegularConfig(ADC1, &reg));
    ovs.enable = 1U;
    ovs.ratio = 1U;     /* code 1 = 4x */
    ovs.shift = 2U;     /* / 4 */
    ovs.triggered = 0U; /* all 4 conversions on one trigger */
    EX_CHECK(ADC_OversamplingConfig(ADC1, &ovs));
    EX_CHECK(ADC_SetSamplingTime(ADC1, CH_PA0, SMP_24_5));
    EX_CHECK(ADC_RegularSequenceConfig(ADC1, seq, 1U));
    EX_CHECK(ADC_EnableDma(ADC1, 1U)); /* circular requests, matches the circular DMA channel */

    EX_CHECK(ADC_Enable(ADC1));
    EX_WAIT_FLAG(ADC_Ready(ADC1, &flag), flag, 10U);
}

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nADC_TimerTrigger: PA0 at 1 kHz (TIM3 TRGO), 4x oversampling, DMA halves\r\n");
    TimerInit();
    DmaInit(); /* DMA channel ready before the ADC can request */
    AdcInit();
    EX_CHECK(ADC_Start(ADC1));      /* arms the hardware trigger, converts nothing yet */
    EX_CHECK(TIM_Enable(TIM3, 1U)); /* first TRGO 1 ms later */

    for (;;)
    {
        if (g_ready != 0U)
        {
            uint16_t lo = g_stats.min;
            uint16_t hi = g_stats.max;
            uint32_t count = g_stats.count;
            uint32_t mean = g_stats.sum / count;
            uint32_t n = g_blocks;
            uint32_t adc_flags = 0U;

            g_ready = 0U; /* the snapshot is taken: the ISR may fill in the next block */
            EX_CHECK(ADC_GetFlags(ADC1, &adc_flags));
            if ((adc_flags & ADC_ISR_OVR) != 0U)
            {
                Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__); /* a result was not fetched by DMA */
            }
            Ex_Print("block ");
            Ex_PrintU32(n);
            Ex_Print(": min ");
            Ex_PrintU32(((uint32_t)lo * VREF_NOMINAL_MV) / 4095U);
            Ex_Print(" mean ");
            Ex_PrintU32((mean * VREF_NOMINAL_MV) / 4095U);
            Ex_Print(" max ");
            Ex_PrintU32(((uint32_t)hi * VREF_NOMINAL_MV) / 4095U);
            Ex_Print(" mV (");
            Ex_PrintU32(count);
            Ex_Print(" samples)\r\n");
            Ex_LedToggle();
        }
        __WFI();
    }
}
