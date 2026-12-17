/* SPDX-License-Identifier: MIT */
/* VREFBUF_Reference: the internal voltage reference buffer drives VREF+ with the 2.048 V scale
 * (datasheet VREFBUF_OUT typ 2.042 V, 2.038 .. 2.046 V), then 2.5 V, five seconds each; the ADC
 * measures VREFINT against that reference, which gives back the VREF+ voltage actually present:
 *   VREF+ = 3000 mV x VREFINT_CAL / VREFINT_DATA   (VREFINT_CAL measured at VREF+ = 3.0 V)
 *
 * HARDWARE CAVEAT. VREFBUF in INTERNAL mode drives the VREF+ pin. On NUCLEO-G0B1RE the MCU pin
 * PF4-VREF+ is wired to AVDD (UM2324, CN5 pin 8 "AVDD" = VREF+): enabling the buffer there would
 * fight the 3.3 V supply. Therefore the default build (EX_VREFPLUS_FREE = 0) leaves VREFBUF in
 * its reset mode (EXTERNAL, pin not driven), only reads the factory trim and measures
 * VREF+ = VDDA. Rebuild with -DEX_VREFPLUS_FREE=1 only on a board where VREF+ is separated from
 * VDDA (on NUCLEO-G0B1RE: a board modification) and has its decoupling capacitor (datasheet CL
 * 0.5 .. 1.5 uF, e.g. 1 uF + 100 nF) to VSSA.
 *
 * Shows: SYSCFG clock (VREFBUF has no own clock bit); VREFBUF_SetScale only with the buffer off
 * (mode EXTERNAL), then VREFBUF_SetMode(INTERNAL) and a bounded poll of VREFBUF_ReadyStatus
 * (BUSY until VRR = 1); ADC calibration repeated after every reference change, with the ADC
 * disabled (the offset calibration depends on VREF+); ES0548 2.6.6 (Rev A offset error with
 * VREF+ < 3 V): the calibration factor is printed and 0x00 / 0x7F reported as the errata case. */
#include "ex_board.h"

#ifndef EX_VREFPLUS_FREE
#define EX_VREFPLUS_FREE 0
#endif

#if SPL_G0_HAS_VREFBUF

#define VREFINT_CAL (*(const volatile uint16_t *)0x1FFF75AAUL)
#define VREFINT_CAL_MV 3000UL
#define VREFINT_CH 13U

/* ADC off -> calibrate -> on, converting VREFINT (channel 13) on each start. */
static void AdcCalibrateAndEnable(void)
{
    uint8_t flag = 0U;
    uint8_t factor = 0U;

    EX_CHECK(ADC_StartCalibration(ADC1));
    EX_WAIT_FLAG(ADC_CalibrationDone(ADC1, &flag), flag, 10U);
    EX_CHECK(ADC_GetCalibrationFactor(ADC1, &factor));
    Ex_Print("ADC calibration factor ");
    Ex_PrintU32((uint32_t)factor);
    Ex_Print(((factor == 0x00U) || (factor == 0x7FU)) ? "  (ES0548 2.6.6 case!)\r\n" : "\r\n");
    EX_CHECK(ADC_Enable(ADC1));
    EX_WAIT_FLAG(ADC_Ready(ADC1, &flag), flag, 10U);
}

static void AdcInit(void)
{
    uint8_t flag = 0U;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_ADC));
    EX_CHECK(ADC_CommonClockConfig(ADC1, ADC_CLOCK_SYNC_DIV2, 0U));
    EX_CHECK(ADC_PowerRegulator(ADC1));
    Ex_DelayMs(1U); /* tADCVREG_STUP 20 us max */
    EX_CHECK(ADC_InternalChannelsConfig(ADC1, ADC_INTERNAL_VREFINT));
    Ex_DelayMs(1U); /* VREFINT start-up */
    /* 12-bit, software start, one channel; sampling code 7 = 160.5 cycles = 20 us. */
    EX_CHECK(ADC_RegularSingleInit(ADC1, VREFINT_CH, 7U));
    EX_WAIT_FLAG(ADC_ChannelConfigReady(ADC1, &flag), flag, 10U);
}

/* Average of 16 VREFINT conversions -> VREF+ in mV. */
static uint32_t MeasureVrefPlus(void)
{
    uint32_t sum = 0U;
    uint32_t i;

    for (i = 0U; i < 16U; i++)
    {
        uint16_t v = 0U;

        EX_CHECK(ADC_Start(ADC1));
        EX_WAIT(ADC_TryRead(ADC1, &v), 5U);
        sum += (uint32_t)v;
    }
    sum /= 16U;
    if (sum == 0U)
    {
        Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__);
    }
    return (VREFINT_CAL_MV * (uint32_t)VREFINT_CAL) / sum;
}

static void Report(const char *what, uint32_t expected_mv)
{
    uint32_t mv = MeasureVrefPlus();

    Ex_Print(what);
    Ex_Print(": VREF+ measured ");
    Ex_PrintU32(mv);
    Ex_Print(" mV (expected ");
    Ex_PrintU32(expected_mv);
    Ex_Print(" mV)\r\n");
}

#if EX_VREFPLUS_FREE
static void AdcDisable(void)
{
    uint8_t flag = 0U;

    EX_CHECK(ADC_StopRegular(ADC1));
    EX_WAIT_FLAG(ADC_RegularStopped(ADC1, &flag), flag, 10U);
    EX_CHECK(ADC_Disable(ADC1));
    EX_WAIT_FLAG(ADC_Disabled(ADC1, &flag), flag, 10U);
}

static void UseScale(uint32_t scale)
{
    AdcDisable();
    EX_CHECK(VREFBUF_SetMode(VREFBUF_MODE_EXTERNAL)); /* buffer off: VRS may change */
    EX_CHECK(VREFBUF_SetScale(scale));
    EX_CHECK(VREFBUF_SetMode(VREFBUF_MODE_INTERNAL));
    EX_WAIT(VREFBUF_ReadyStatus(), 10U); /* BUSY until VRR = 1; STATE would be fatal */
    AdcCalibrateAndEnable();
}
#endif

int main(void)
{
    uint32_t trim = 0U;

    Ex_Init();
    Ex_Print("\r\nVREFBUF_Reference: VREF+ from the internal buffer, checked with VREFINT\r\n");
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_SYSCFG));
    EX_CHECK(VREFBUF_GetTrim(&trim));
    Ex_Print("VREFBUF factory trim ");
    Ex_PrintU32(trim);
    Ex_Print("\r\n");
    AdcInit();
    AdcCalibrateAndEnable();

#if EX_VREFPLUS_FREE
    for (;;)
    {
        uint32_t i;

        UseScale(VREFBUF_SCALE_2V048);
        for (i = 0U; i < 5U; i++)
        {
            Report("2.048 V scale", 2042U); /* datasheet VREFBUF_OUT typ for VRS = 0 */
            Ex_DelayMs(1000U);
        }
        UseScale(VREFBUF_SCALE_2V5);
        for (i = 0U; i < 5U; i++)
        {
            Report("2.5 V scale  ", 2500U);
            Ex_DelayMs(1000U);
        }
        Ex_LedToggle();
    }
#else
    Ex_Print("VREF+ is tied to VDDA on this board: VREFBUF stays off (EXTERNAL).\r\n"
             "Rebuild with -DEX_VREFPLUS_FREE=1 on a board with a free VREF+ pin.\r\n");
    for (;;)
    {
        Report("VREFBUF off  ", 3300U);
        Ex_LedToggle();
        Ex_DelayMs(1000U);
    }
#endif
}

#else /* no VREFBUF on this SKU */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nVREFBUF_Reference: needs a SKU with VREFBUF\r\n");
    for (;;)
    {
    }
}

#endif
