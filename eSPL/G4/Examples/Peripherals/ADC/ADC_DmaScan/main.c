/* SPDX-License-Identifier: MIT */
/* ADC_DmaScan: ADC1 converts four channels without a pause (continuous scan) and DMA1 channel 1
 * stores every result in a circular RAM buffer; the CPU only averages the buffer twice a second
 * and prints the results.
 *
 *   rank 1  ADC1_IN1   PA0 (Arduino A0)       sampling 24.5 cycles (code 3)
 *   rank 2  ADC1_IN2   PA1 (Arduino A1)       sampling 24.5 cycles (code 3)
 *   rank 3  ADC1_IN16  temperature sensor VTS sampling 92.5 cycles (code 5)
 *   rank 4  ADC1_IN18  VREFINT                sampling 92.5 cycles (code 5)
 *
 * Clock: HSI16 after reset, HCLK 16 MHz; ADC clock adc_hclk / 4 = 4 MHz (synchronous mode, no RCC
 * kernel clock needed). 12-bit conversion = sampling + 12.5 cycles: one scan takes
 * 2 x (24.5 + 12.5) + 2 x (92.5 + 12.5) = 284 cycles = 71 us. 92.5 cycles = 23 us is above the
 * datasheet minimum sampling time of the internal channels (VTS 5 us, VREFINT 4 us). The buffer
 * holds 16 scans (64 results, 1.1 ms); the mean of 16 samples per channel removes noise.
 * VREF+ = 3000 mV x VREFINT_CAL / VREFINT_DATA (VREFINT_CAL measured at VREF+ = 3.0 V). On the
 * NUCLEO board VREF+ comes from JP8 (TL1431 3.25 V or VDD), so this is VREF+, not always VDDA.
 *
 * Shows: buffer index n % 4 = sequence rank n % 4 (the library does not link sequence and DMA:
 * caller duty CCL-2 ADC-06), DMA count 64 = a multiple of the sequence length, circular ADC DMA
 * (ADC_EnableDma(adc, 1)) together with a circular DMA channel, DMA channel enabled before
 * ADC_Start; calibration done before ADC_EnableDma (DMAEN must be 0 during calibration, CCL-2
 * ADC-01b); separate clocks for DMA1 and DMAMUX1 on G4; DMAMUX request 5 = ADC1 (RM0440 Table
 * 93); OVRMOD = 0 so that a DMA which falls behind shows up as OVR (checked, fatal) instead of
 * silently lost samples; DMA TE checked.
 * Errata: ES0431 2.5.9 (first conversion after calibration may be wrong): only the very first
 * scan is affected; the circular buffer overwrites it after 1.1 ms, long before the first print.
 * ES0431 2.5.8 (Rev Z only, REV_ID 0x2001): a channel switch in scan mode disturbs the DNL; the
 * workaround there is to convert each input twice and keep the first result. The program prints
 * REV_ID and warns on Rev Z. */
#include "ex_board.h"

#define VREFINT_CAL (*(const volatile uint16_t *)0x1FFF75AAUL) /* datasheet, at VREF+ 3.0 V */
#define VREFINT_CAL_MV 3000UL
#define DMAMUX_REQ_ADC1 5U /* RM0440 Table 93 */
#define CH_PA0 1U
#define CH_PA1 2U
#define CH_VTS 16U
#define CH_VREFINT 18U
#define SMP_24_5 3U /* 24.5 ADC cycles */
#define SMP_92_5 5U /* 92.5 ADC cycles */
#define RANKS 4U
#define SCANS 16U
#define DMA_FLAG_TE 0x8U
#define REV_ID_Z 0x2001U

static volatile uint16_t g_buf[RANKS * SCANS];

static void AnalogPins(void)
{
    GPIO_InitTypeDef pin;

    EX_CHECK(RCC_GpioClockEnable(GPIOA));
    GPIO_StructInit(&pin);
    pin.pins = (1UL << 0U) | (1UL << 1U);
    pin.mode = (uint32_t)GPIO_MODE_ANALOG;
    pin.pull = (uint32_t)GPIO_NO_PULL;
    EX_CHECK(GPIO_Init(GPIOA, &pin));
}

static void DmaStart(void)
{
    DMA_InitTypeDef cfg;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DMAMUX1));
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DMA1));
    cfg.peripheral_address = (uint32_t)&ADC1->DR;
    cfg.memory_address = (uint32_t)&g_buf[0];
    cfg.direction = 0U; /* peripheral -> memory */
    cfg.count = (uint16_t)(RANKS * SCANS);
    cfg.peripheral_width = 1U; /* 16 bit: right-aligned 12-bit result */
    cfg.memory_width = 1U;
    cfg.peripheral_increment = 0U;
    cfg.memory_increment = 1U;
    cfg.circular = 1U;
    cfg.priority = 2U;
    EX_CHECK(DMAMUX_SetRequest(DMA1_Channel1, DMAMUX_REQ_ADC1)); /* channel still disabled */
    EX_CHECK(DMA_Init(DMA1_Channel1, &cfg));
    EX_CHECK(DMA_Enable(DMA1_Channel1, 1U)); /* now waits for ADC requests */
}

static void AdcStart(void)
{
    static const uint8_t seq[RANKS] = {CH_PA0, CH_PA1, CH_VTS, CH_VREFINT};
    ADC_RegularConfigTypeDef reg;
    uint8_t flag = 0U;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_ADC12));
    EX_CHECK(ADC_CommonClockConfig(ADC1, ADC_CLOCK_SYNC_DIV4, 0U)); /* 4 MHz, errata-safe */
    EX_CHECK(ADC_PowerRegulator(ADC1));
    Ex_DelayMs(1U);                       /* tADCVREG_STUP 20 us max (datasheet) */
    EX_CHECK(ADC_StartCalibration(ADC1)); /* single-ended; DMAEN is still 0 */
    EX_WAIT_FLAG(ADC_CalibrationDone(ADC1, &flag), flag, 10U);
    Ex_DelayMs(1U); /* >= 4 ADC clocks between the end of calibration and ADEN */

    EX_CHECK(ADC_InternalChannelsConfig(ADC1, ADC_INTERNAL_VREFINT | ADC_INTERNAL_VTS));
    Ex_DelayMs(1U); /* sensor start-up tSTART 120 us max (datasheet) */
    reg.resolution = ADC_RES_12BIT;
    reg.align = ADC_ALIGN_RIGHT;
    reg.continuous = 1U; /* one ADC_Start, scans forever */
    reg.disc_count = 0U;
    reg.ext_sel = 0U;
    reg.ext_edge = ADC_EDGE_SOFTWARE;
    reg.overrun_overwrite = 0U; /* a lost DMA request sets OVR and stays visible */
    EX_CHECK(ADC_RegularConfig(ADC1, &reg));
    EX_CHECK(ADC_SetSamplingTime(ADC1, CH_PA0, SMP_24_5));
    EX_CHECK(ADC_SetSamplingTime(ADC1, CH_PA1, SMP_24_5));
    EX_CHECK(ADC_SetSamplingTime(ADC1, CH_VTS, SMP_92_5));
    EX_CHECK(ADC_SetSamplingTime(ADC1, CH_VREFINT, SMP_92_5));
    EX_CHECK(ADC_RegularSequenceConfig(ADC1, seq, (uint8_t)RANKS));
    EX_CHECK(ADC_EnableDma(ADC1, 1U)); /* DMACFG = 1: requests keep coming after the count wraps */

    EX_CHECK(ADC_Enable(ADC1));
    EX_WAIT_FLAG(ADC_Ready(ADC1, &flag), flag, 10U);
    EX_CHECK(ADC_Start(ADC1)); /* the DMA channel is already enabled */
}

static void PrintMv(const char *name, uint32_t raw, uint32_t vref_mv)
{
    Ex_Print(name);
    Ex_PrintU32((raw * vref_mv) / 4095U);
    Ex_Print(" mV");
}

int main(void)
{
    uint16_t dev_id = 0U;
    uint16_t rev_id = 0U;

    Ex_Init();
    Ex_Print("\r\nADC_DmaScan: PA0, PA1, VTS, VREFINT by circular DMA\r\n");
    EX_CHECK(DBGMCU_GetIdCode(&dev_id, &rev_id));
    Ex_Print("DEV_ID ");
    Ex_PrintHex(dev_id);
    Ex_Print(", REV_ID ");
    Ex_PrintHex(rev_id);
    Ex_Print((rev_id == REV_ID_Z) ? "  (Rev Z: ES0431 2.5.8 scan DNL errata applies)\r\n" : "\r\n");
    AnalogPins();
    DmaStart(); /* the DMA channel must be ready before the first ADC request */
    AdcStart();

    for (;;)
    {
        uint32_t sum[RANKS] = {0U, 0U, 0U, 0U};
        uint32_t adc_flags = 0U;
        uint8_t dma_flags = 0U;
        uint32_t vref_mv;
        uint32_t i;

        Ex_DelayMs(500U);
        EX_CHECK(ADC_GetFlags(ADC1, &adc_flags));
        if ((adc_flags & ADC_ISR_OVR) != 0U)
        {
            Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__); /* DMA missed a result */
        }
        EX_CHECK(DMA_Flags(DMA1_Channel1, &dma_flags));
        if ((dma_flags & DMA_FLAG_TE) != 0U)
        {
            Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__); /* DMA bus error */
        }

        /* The DMA keeps writing during the loop: each slot is a valid sample of its rank
         * (CCL-2 DMA-13: every 16-bit slot is written atomically). */
        for (i = 0U; i < (RANKS * SCANS); i++)
        {
            sum[i % RANKS] += (uint32_t)g_buf[i];
        }
        for (i = 0U; i < RANKS; i++)
        {
            sum[i] /= SCANS;
        }
        if (sum[3] == 0U)
        {
            Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__); /* VREFINT reads 0: no division by 0 */
        }
        vref_mv = (VREFINT_CAL_MV * (uint32_t)VREFINT_CAL) / sum[3];

        PrintMv("PA0 ", sum[0], vref_mv);
        PrintMv(", PA1 ", sum[1], vref_mv);
        Ex_Print(", VTS raw ");
        Ex_PrintU32(sum[2]);
        Ex_Print(", VREF+ ");
        Ex_PrintU32(vref_mv);
        Ex_Print(" mV\r\n");
        Ex_LedToggle(); /* alive */
    }
}
