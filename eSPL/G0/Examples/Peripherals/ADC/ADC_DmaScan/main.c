/* SPDX-License-Identifier: MIT */
/* ADC_DmaScan: the ADC converts four channels without a pause (continuous mode) and DMA1
 * channel 1 stores every result in a circular RAM buffer; the CPU only averages the buffer
 * twice a second and prints the results.
 *
 *   rank 1  IN0      PA0 (Arduino A0)          sampling 39.5 cycles  (SMP1)
 *   rank 2  IN1      PA1 (Arduino A1)          sampling 39.5 cycles  (SMP1)
 *   rank 3  IN12     temperature sensor VSENSE sampling 160.5 cycles (SMP2)
 *   rank 4  IN13     VREFINT                   sampling 160.5 cycles (SMP2)
 *
 * ADC clock PCLK / 2 = 8 MHz: one scan takes 2 x (39.5 + 12.5) + 2 x (160.5 + 12.5) = 450 cycles
 * = 56 us. The buffer holds 16 scans; the average of 16 samples per channel removes noise.
 *
 * Shows: forward channel mask (lowest channel first, so buffer index % 4 is the rank); two
 * sampling times with the SMPSEL channel mask (internal channels need the long one: datasheet
 * minimum 4 us for VREFINT, 5 us for VSENSE); ADC_EnableDma(circular) with the ADC disabled;
 * the DMA caller duties: DMA1 clock, DMAMUX request 5 = ADC (RM0444 Table 55), channel enabled
 * before ADC_Start; OVRMOD = 0 so that a DMA which falls behind shows up as OVR (checked, fatal)
 * instead of silently lost samples. */
#include "ex_board.h"

#define VREFINT_CAL (*(const volatile uint16_t *)0x1FFF75AAUL) /* at VDDA = 3.0 V, datasheet */
#define VREFINT_CAL_MV 3000UL
#define DMAMUX_REQ_ADC 5U /* RM0444 Table 55 */
#define RANKS 4U
#define SCANS 16U
#define DMA_FLAG_TE 0x8U

static volatile uint16_t g_buf[RANKS * SCANS];

static void AnalogPins(void)
{
    GPIO_InitTypeDef pin;

    EX_CHECK(RCC_GpioClockEnable(GPIOA));
    GPIO_StructInit(&pin);
    pin.pins = (1UL << 0U) | (1UL << 1U);
    pin.mode = (uint32_t)GPIO_MODE_ANALOG;
    EX_CHECK(GPIO_Init(GPIOA, &pin));
}

static void DmaStart(void)
{
    DMA_InitTypeDef cfg;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DMA1)); /* also clocks DMAMUX */
    cfg.peripheral_address = (uint32_t)&ADC1->DR;
    cfg.memory_address = (uint32_t)&g_buf[0];
    cfg.direction = 0U; /* peripheral -> memory */
    cfg.count = (uint16_t)(RANKS * SCANS);
    cfg.peripheral_width = 1U; /* 16 bit */
    cfg.memory_width = 1U;
    cfg.peripheral_increment = 0U;
    cfg.memory_increment = 1U;
    cfg.circular = 1U;
    cfg.priority = 2U;
    EX_CHECK(DMA_Init(DMA1_Channel1, &cfg));
    EX_CHECK(DMAMUX_SetRequest(DMA1_Channel1, DMAMUX_REQ_ADC));
    EX_CHECK(DMA_Enable(DMA1_Channel1, 1U)); /* waits for ADC requests */
}

static void AdcStart(void)
{
    ADC_RegularConfigTypeDef reg = {0};
    ADC_ChannelConfigTypeDef ch = {0};
    uint8_t flag = 0U;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_ADC));
    EX_CHECK(ADC_CommonClockConfig(ADC1, ADC_CLOCK_SYNC_DIV2, 0U));
    EX_CHECK(ADC_PowerRegulator(ADC1));
    Ex_DelayMs(1U);                       /* tADCVREG_STUP 20 us max */
    EX_CHECK(ADC_StartCalibration(ADC1)); /* DMA must still be off in CFGR1 */
    EX_WAIT_FLAG(ADC_CalibrationDone(ADC1, &flag), flag, 10U);

    EX_CHECK(ADC_InternalChannelsConfig(ADC1, ADC_INTERNAL_VREFINT | ADC_INTERNAL_VTS));
    Ex_DelayMs(1U); /* VREFINT / sensor start-up (datasheet tSTART 120 us max) */
    reg.resolution = ADC_RES_12BIT;
    reg.align = ADC_ALIGN_RIGHT;
    reg.continuous = 1U; /* one ADC_Start, scans forever */
    reg.ext_edge = ADC_EDGE_SOFTWARE;
    reg.overrun_overwrite = 0U; /* lost DMA request -> OVR stays visible */
    EX_CHECK(ADC_RegularConfig(ADC1, &reg));
    ch.mode = ADC_SEQ_FORWARD;
    ch.mask = (1UL << 0U) | (1UL << 1U) | (1UL << 12U) | (1UL << 13U);
    EX_WAIT(ADC_ChannelConfig(ADC1, &ch), 10U);
    EX_WAIT_FLAG(ADC_ChannelConfigReady(ADC1, &flag), flag, 10U);
    /* SMP1 code 5 = 39.5 cycles for the pins, SMP2 code 7 = 160.5 cycles for IN12 / IN13. */
    EX_CHECK(ADC_SamplingConfig(ADC1, 5U, 7U, (1UL << 12U) | (1UL << 13U)));
    EX_CHECK(ADC_EnableDma(ADC1, 1U)); /* circular DMA requests, ADC still disabled */

    EX_CHECK(ADC_Enable(ADC1));
    EX_WAIT_FLAG(ADC_Ready(ADC1, &flag), flag, 10U);
    EX_CHECK(ADC_Start(ADC1));
}

static void PrintMv(const char *name, uint32_t raw, uint32_t vdda_mv)
{
    Ex_Print(name);
    Ex_PrintU32((raw * vdda_mv) / 4095U);
    Ex_Print(" mV");
}

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nADC_DmaScan: PA0, PA1, VSENSE, VREFINT by circular DMA\r\n");
    AnalogPins();
    DmaStart(); /* the DMA channel must be ready before the first ADC request */
    AdcStart();

    for (;;)
    {
        uint32_t sum[RANKS] = {0U, 0U, 0U, 0U};
        uint32_t adc_flags = 0U;
        uint8_t dma_flags = 0U;
        uint32_t vdda_mv;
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

        /* The DMA keeps writing during the loop: each slot is a valid sample of its rank. */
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
        vdda_mv = (VREFINT_CAL_MV * (uint32_t)VREFINT_CAL) / sum[3];

        PrintMv("PA0 ", sum[0], vdda_mv);
        PrintMv(", PA1 ", sum[1], vdda_mv);
        Ex_Print(", VSENSE raw ");
        Ex_PrintU32(sum[2]);
        Ex_Print(", VDDA ");
        Ex_PrintU32(vdda_mv);
        Ex_Print(" mV\r\n");
        Ex_LedToggle(); /* alive */
    }
}
