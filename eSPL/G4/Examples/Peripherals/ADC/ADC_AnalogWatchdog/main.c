/* SPDX-License-Identifier: MIT */
/* ADC_AnalogWatchdog: analog watchdog 1 (AWD1) watches PA0 (Arduino A0, ADC1_IN1) against the
 * window 1241..2482 (about 1.0 V .. 2.0 V at VREF+ = 3.3 V). The LED is on while PA0 is outside
 * the window; every change of state is printed with the voltage.
 *
 * The ADC converts PA0 continuously and compares every result with the window in hardware; the
 * AWD1 filter (TR1.AWDFILT = 3) sets the flag only after 4 consecutive out-of-window
 * conversions, so a single noise spike is ignored. DMA1 channel 1 copies every result into one
 * RAM word (circular, count 1): DR is always read, OVR cannot occur, and the main loop sees the
 * latest value without touching DR. Every 20 ms the main loop reads and clears the AWD1 flag:
 * flag set = PA0 was outside the window during the last 20 ms.
 *
 * Timing: HCLK 16 MHz, ADC clock adc_hclk / 4 = 4 MHz, sampling 640.5 cycles (high source
 * impedance allowed, e.g. a potentiometer) + 12.5 = 653 cycles = 163 us per conversion, about
 * 120 conversions per 20 ms poll. Continuous mode keeps the gap between conversions far below
 * 1 ms (ES0431 2.5.9 only hits the very first conversion; the filter absorbs one bad sample).
 *
 * Shows: ADC_Awd1Config after ADC_RegularConfig (thresholds are checked against the current
 * resolution), guarded channel also in the regular sequence (caller duty), single-channel mode
 * (AWD1SGL = 1, AWD1CH = 1), the AWD filter; ADC_ClearFlags for AWD1 (W1C, only the flag this
 * code owns). The driver has no ADC interrupt-enable API (ADC_IER), so the flag is polled; with
 * an interrupt the same handling would move into ADC1_2_IRQHandler.
 * Errata ES0431 2.5.4: ADC_AWD1_OUT (the signal to the timers) is also reset by non-guarded
 * channels; not used here, and only the guarded channel is converted. */
#include "ex_board.h"

#define AWD_LOW 1241U  /* 1.0 V x 4095 / 3.3 V */
#define AWD_HIGH 2482U /* 2.0 V x 4095 / 3.3 V */
#define VREF_NOMINAL_MV 3300U
#define DMAMUX_REQ_ADC1 5U /* RM0440 Table 93 */
#define CH_PA0 1U
#define SMP_640_5 7U
#define AWD_FILTER_4 3U /* AWDFILT = n: n + 1 consecutive detections */
#define DMA_FLAG_TE 0x8U

static volatile uint16_t g_latest; /* written by DMA after every conversion */

static void DmaInit(void)
{
    DMA_InitTypeDef cfg;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DMAMUX1));
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DMA1));
    cfg.peripheral_address = (uint32_t)&ADC1->DR;
    cfg.memory_address = (uint32_t)&g_latest;
    cfg.direction = 0U;
    cfg.count = 1U;
    cfg.peripheral_width = 1U;
    cfg.memory_width = 1U;
    cfg.peripheral_increment = 0U;
    cfg.memory_increment = 0U; /* one fixed item (CCL-2 DMA-10) */
    cfg.circular = 1U;
    cfg.priority = 1U;
    EX_CHECK(DMAMUX_SetRequest(DMA1_Channel1, DMAMUX_REQ_ADC1));
    EX_CHECK(DMA_Init(DMA1_Channel1, &cfg));
    EX_CHECK(DMA_Enable(DMA1_Channel1, 1U));
}

static void AdcInit(void)
{
    static const uint8_t seq[1] = {CH_PA0};
    GPIO_InitTypeDef pin;
    ADC_RegularConfigTypeDef reg;
    ADC_Awd1ConfigTypeDef awd;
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

    reg.resolution = ADC_RES_12BIT; /* first: AWD thresholds are checked against RES */
    reg.align = ADC_ALIGN_RIGHT;
    reg.continuous = 1U;
    reg.disc_count = 0U;
    reg.ext_sel = 0U;
    reg.ext_edge = ADC_EDGE_SOFTWARE;
    reg.overrun_overwrite = 0U; /* the DMA reads every result; OVR would be a real error */
    EX_CHECK(ADC_RegularConfig(ADC1, &reg));
    EX_CHECK(ADC_SetSamplingTime(ADC1, CH_PA0, SMP_640_5));
    EX_CHECK(ADC_RegularSequenceConfig(ADC1, seq, 1U));
    EX_CHECK(ADC_EnableDma(ADC1, 1U));

    awd.low = (uint16_t)AWD_LOW;
    awd.high = (uint16_t)AWD_HIGH;
    awd.enable = 1U;
    awd.single = 1U;
    awd.channel = CH_PA0; /* also in the regular sequence (caller duty) */
    awd.filter = AWD_FILTER_4;
    EX_CHECK(ADC_Awd1Config(ADC1, &awd));

    EX_CHECK(ADC_Enable(ADC1));
    EX_WAIT_FLAG(ADC_Ready(ADC1, &flag), flag, 10U);
}

int main(void)
{
    uint8_t shown = 2U; /* neither 0 nor 1: the first state is always printed */

    Ex_Init();
    Ex_Print("\r\nADC_AnalogWatchdog: PA0 window 1.0 V .. 2.0 V (AWD1, filter 4)\r\n");
    DmaInit();
    AdcInit();
    EX_CHECK(ADC_ClearFlags(ADC1, ADC_ISR_AWD1)); /* no stale event from the set-up */
    EX_CHECK(ADC_Start(ADC1));

    for (;;)
    {
        uint32_t flags = 0U;
        uint8_t dma_flags = 0U;
        uint8_t outside;
        uint16_t value;

        Ex_DelayMs(20U);
        EX_CHECK(ADC_GetFlags(ADC1, &flags));
        EX_CHECK(DMA_Flags(DMA1_Channel1, &dma_flags));
        if (((flags & ADC_ISR_OVR) != 0U) || ((dma_flags & DMA_FLAG_TE) != 0U))
        {
            Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__); /* result lost or DMA bus error */
        }
        outside = ((flags & ADC_ISR_AWD1) != 0U) ? 1U : 0U;
        if (outside != 0U)
        {
            EX_CHECK(ADC_ClearFlags(ADC1, ADC_ISR_AWD1)); /* re-armed for the next 20 ms */
        }
        value = g_latest;

        if (outside != shown)
        {
            shown = outside;
            Ex_Led(outside);
            Ex_Print((outside != 0U) ? "OUTSIDE window: PA0 " : "inside window:  PA0 ");
            Ex_PrintU32(((uint32_t)value * VREF_NOMINAL_MV) / 4095U);
            Ex_Print(" mV (raw ");
            Ex_PrintU32((uint32_t)value);
            Ex_Print(")\r\n");
        }
    }
}
