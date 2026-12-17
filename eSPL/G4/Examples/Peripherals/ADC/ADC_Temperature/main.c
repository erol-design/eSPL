/* SPDX-License-Identifier: MIT */
/* ADC_Temperature: die temperature from the internal sensor (VTS, ADC1_IN16) once a second, with
 * the factory calibration values and VREF+ compensation from VREFINT (ADC1_IN18); hardware
 * oversampling 16x with a 4-bit shift gives a quiet 12-bit result.
 *
 * Factory values (datasheet "Temperature sensor / internal voltage reference calibration
 * values"), all measured at VDDA = VREF+ = 3.0 V:
 *   TS_CAL1     0x1FFF75A8  sensor at 30 C
 *   TS_CAL2     0x1FFF75CA  sensor at 130 C
 *   VREFINT_CAL 0x1FFF75AA  VREFINT
 * Calculation (RM0440 21.4.31 / 21.4.33):
 *   VREF+ = 3000 mV x VREFINT_CAL / VREFINT_DATA
 *   TS3V  = TS_DATA x VREF+ / 3000 mV      (the reading the sensor would give at VREF+ = 3.0 V)
 *   T     = 30 C + (TS3V - TS_CAL1) x (130 C - 30 C) / (TS_CAL2 - TS_CAL1)
 * The ADC result is a ratio to VREF+; on the NUCLEO board VREF+ comes from JP8 (TL1431 3.25 V or
 * VDD), which is why the compensation uses the measured VREF+ and not a nominal 3.3 V.
 *
 * Clock: HCLK 16 MHz (HSI16), ADC clock adc_hclk / 4 = 4 MHz. Sampling 92.5 cycles = 23 us
 * (datasheet minimum: VTS 5 us, VREFINT 4 us). One oversampled rank = 16 x (92.5 + 12.5) = 1680
 * cycles = 0.42 ms; the two-rank sequence takes 0.84 ms.
 *
 * Shows: ADC_InternalChannelsConfig (VSENSESEL and VREFEN in the common ADC12 block) and the
 * sensor start-up wait (caller duty); ADC_OversamplingConfig ratio code 3 = 16x, shift 4: the
 * library rejects settings whose result would exceed 16 bits (12 + 4 - 4 = 12 here, RM0440
 * 21.4.29); a software-started two-rank sequence read rank by rank with ADC_TryRead (OVRMOD = 0:
 * a late read would show OVR as SPL_ERR_HW, not a wrong value).
 * Errata ES0431 2.5.9 (all revisions): a conversion done more than 1 ms after calibration or the
 * previous conversion may be wrong. The program converts once a second, so every measurement
 * runs the sequence twice and keeps only the second result. */
#include "ex_board.h"

#define TS_CAL1 (*(const volatile uint16_t *)0x1FFF75A8UL)
#define TS_CAL2 (*(const volatile uint16_t *)0x1FFF75CAUL)
#define VREFINT_CAL (*(const volatile uint16_t *)0x1FFF75AAUL)
#define CAL_MV 3000L
#define TS_CAL1_C 30L
#define TS_CAL2_C 130L
#define CH_VTS 16U
#define CH_VREFINT 18U
#define SMP_92_5 5U /* 92.5 ADC cycles */

static void AdcInit(void)
{
    static const uint8_t seq[2] = {CH_VTS, CH_VREFINT};
    ADC_RegularConfigTypeDef reg;
    ADC_OversamplingTypeDef ovs;
    uint8_t flag = 0U;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_ADC12));
    EX_CHECK(ADC_CommonClockConfig(ADC1, ADC_CLOCK_SYNC_DIV4, 0U));
    EX_CHECK(ADC_PowerRegulator(ADC1));
    Ex_DelayMs(1U); /* tADCVREG_STUP 20 us max */
    EX_CHECK(ADC_StartCalibration(ADC1));
    EX_WAIT_FLAG(ADC_CalibrationDone(ADC1, &flag), flag, 10U);
    Ex_DelayMs(1U); /* >= 4 ADC clocks before ADEN */

    EX_CHECK(ADC_InternalChannelsConfig(ADC1, ADC_INTERNAL_VTS | ADC_INTERNAL_VREFINT));
    Ex_DelayMs(1U); /* sensor start-up tSTART 120 us max (datasheet) */
    reg.resolution = ADC_RES_12BIT;
    reg.align = ADC_ALIGN_RIGHT; /* oversampling needs right alignment */
    reg.continuous = 0U;
    reg.disc_count = 0U;
    reg.ext_sel = 0U;
    reg.ext_edge = ADC_EDGE_SOFTWARE;
    reg.overrun_overwrite = 0U;
    EX_CHECK(ADC_RegularConfig(ADC1, &reg));
    ovs.enable = 1U;
    ovs.ratio = 3U; /* code 3 = 16x: sum up to 16 x 4095 = 16 bits */
    ovs.shift = 4U; /* / 16 -> 12-bit average */
    ovs.triggered = 0U;
    EX_CHECK(ADC_OversamplingConfig(ADC1, &ovs));
    EX_CHECK(ADC_SetSamplingTime(ADC1, CH_VTS, SMP_92_5));
    EX_CHECK(ADC_SetSamplingTime(ADC1, CH_VREFINT, SMP_92_5));
    EX_CHECK(ADC_RegularSequenceConfig(ADC1, seq, 2U));

    EX_CHECK(ADC_Enable(ADC1));
    EX_WAIT_FLAG(ADC_Ready(ADC1, &flag), flag, 10U);
}

/* One pass of the two-rank sequence; single mode, so ADSTART clears by itself at EOS. */
static void ConvertSequence(uint16_t *ts, uint16_t *vref)
{
    EX_CHECK(ADC_Start(ADC1));
    EX_WAIT(ADC_TryRead(ADC1, ts), 5U);   /* rank 1: VTS, 0.42 ms */
    EX_WAIT(ADC_TryRead(ADC1, vref), 5U); /* rank 2: VREFINT */
}

/* Prints a value in tenths as [-]x.y */
static void PrintTenths(int32_t tenths)
{
    uint32_t mag;

    if (tenths < 0)
    {
        Ex_Print("-");
        mag = (uint32_t)(-tenths);
    }
    else
    {
        mag = (uint32_t)tenths;
    }
    Ex_PrintU32(mag / 10U);
    Ex_Print(".");
    Ex_PrintU32(mag % 10U);
}

int main(void)
{
    int32_t cal1;
    int32_t cal2;

    Ex_Init();
    Ex_Print("\r\nADC_Temperature: internal sensor, factory calibration, 16x oversampling\r\n");
    cal1 = (int32_t)TS_CAL1;
    cal2 = (int32_t)TS_CAL2;
    Ex_Print("TS_CAL1 ");
    Ex_PrintU32((uint32_t)cal1);
    Ex_Print(", TS_CAL2 ");
    Ex_PrintU32((uint32_t)cal2);
    Ex_Print(", VREFINT_CAL ");
    Ex_PrintU32((uint32_t)VREFINT_CAL);
    Ex_Print("\r\n");
    if ((cal2 <= cal1) || (VREFINT_CAL == 0U) || (VREFINT_CAL == 0xFFFFU))
    {
        Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__); /* calibration words implausible */
    }
    AdcInit();

    for (;;)
    {
        uint16_t ts = 0U;
        uint16_t vref = 0U;
        int32_t vref_mv;
        int32_t ts3v10;
        int32_t t10; /* tenths of C */

        ConvertSequence(&ts, &vref); /* ES0431 2.5.9: > 1 ms since the last one, discarded */
        ConvertSequence(&ts, &vref); /* kept */
        if (vref == 0U)
        {
            Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__); /* no division by 0 */
        }
        vref_mv = (CAL_MV * (int32_t)VREFINT_CAL) / (int32_t)vref;
        /* TS3V x 10 keeps one more digit before the division. */
        ts3v10 = ((int32_t)ts * vref_mv * 10) / CAL_MV;
        t10 =
            (TS_CAL1_C * 10) + (((ts3v10 - (cal1 * 10)) * (TS_CAL2_C - TS_CAL1_C)) / (cal2 - cal1));

        Ex_Print("T = ");
        PrintTenths(t10);
        Ex_Print(" C (VTS raw ");
        Ex_PrintU32((uint32_t)ts);
        Ex_Print(", VREFINT raw ");
        Ex_PrintU32((uint32_t)vref);
        Ex_Print(", VREF+ ");
        Ex_PrintU32((uint32_t)vref_mv);
        Ex_Print(" mV)\r\n");
        Ex_LedToggle();
        Ex_DelayMs(1000U);
    }
}
