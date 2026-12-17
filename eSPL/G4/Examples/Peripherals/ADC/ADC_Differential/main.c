/* SPDX-License-Identifier: MIT */
/* ADC_Differential: ADC1 channel 1 in differential mode measures PA0 (Arduino A0, VINP1) minus
 * PA1 (Arduino A1, VINN1 = the pin of channel 2) twice a second; a second, single-ended rank
 * converts VREFINT to know VREF+. The signed difference is printed in millivolts.
 *
 * Differential result (RM0440 21.4.10, 12 bit): offset binary, 2048 at zero difference,
 *   Vdiff = (DATA - 2048) x VREF+ / 2048,   range -VREF+ .. +VREF+ (1 LSB = 2 x VREF+ / 4096).
 * Both pins must stay within VSSA .. VREF+; the datasheet specifies the best accuracy with the
 * common-mode voltage (VINP + VINN) / 2 near VREF+ / 2.
 * VREF+ = 3000 mV x VREFINT_CAL / VREFINT_DATA (single-ended rank 2).
 * Clock: HCLK 16 MHz, ADC clock adc_hclk / 4 = 4 MHz, sampling 92.5 cycles (23 us) for both
 * ranks; a two-rank sequence takes 2 x 105 = 210 cycles = 53 us.
 *
 * Shows: ADC_SetDifferentialChannels (DIFSEL bit 1) with the ADC fully disabled, then a
 * calibration in each input mode: single-ended (for VREFINT) and differential (for channel 1);
 * the ADC keeps both factors and uses the right one per channel (ADC_GetCalibrationFactors
 * prints them). Caller duties: channel 2 (the negative input of the pair) is not put in the
 * sequence, the internal channels are never differential (the driver returns PARAM),
 * signed conversion of the offset-binary result is the caller's.
 * Errata ES0431 2.5.9: conversions every 500 ms are more than 1 ms apart, so each measurement
 * runs the sequence twice and keeps only the second result. */
#include "ex_board.h"

#define VREFINT_CAL (*(const volatile uint16_t *)0x1FFF75AAUL)
#define VREFINT_CAL_MV 3000L
#define CH_DIFF_PA0_PA1 1U /* VINP1 = PA0, VINN1 = PA1 */
#define CH_VREFINT 18U
#define SMP_92_5 5U
#define DIFF_ZERO 2048L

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

static void AdcInit(void)
{
    static const uint8_t seq[2] = {CH_DIFF_PA0_PA1, CH_VREFINT};
    ADC_RegularConfigTypeDef reg;
    uint8_t flag = 0U;
    uint8_t cal_single = 0U;
    uint8_t cal_diff = 0U;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_ADC12));
    EX_CHECK(ADC_CommonClockConfig(ADC1, ADC_CLOCK_SYNC_DIV4, 0U));
    EX_CHECK(ADC_PowerRegulator(ADC1));
    Ex_DelayMs(1U); /* tADCVREG_STUP 20 us max */

    /* DIFSEL first (ADEN = 0), then calibrate in both modes: a calibration done before a DIFSEL
     * change does not cover the new mode of the channel. */
    EX_CHECK(ADC_SetDifferentialChannels(ADC1, 1UL << CH_DIFF_PA0_PA1));
    EX_CHECK(ADC_StartCalibrationMode(ADC1, ADC_CAL_SINGLE));
    EX_WAIT_FLAG(ADC_CalibrationDone(ADC1, &flag), flag, 10U);
    EX_CHECK(ADC_StartCalibrationMode(ADC1, ADC_CAL_DIFF));
    EX_WAIT_FLAG(ADC_CalibrationDone(ADC1, &flag), flag, 10U);
    EX_CHECK(ADC_GetCalibrationFactors(ADC1, &cal_single, &cal_diff));
    Ex_Print("calibration factors: single ");
    Ex_PrintU32(cal_single);
    Ex_Print(", differential ");
    Ex_PrintU32(cal_diff);
    Ex_Print("\r\n");
    Ex_DelayMs(1U); /* >= 4 ADC clocks before ADEN */

    EX_CHECK(ADC_InternalChannelsConfig(ADC1, ADC_INTERNAL_VREFINT));
    Ex_DelayMs(1U); /* VREFINT start-up (datasheet) */
    reg.resolution = ADC_RES_12BIT;
    reg.align = ADC_ALIGN_RIGHT;
    reg.continuous = 0U;
    reg.disc_count = 0U;
    reg.ext_sel = 0U;
    reg.ext_edge = ADC_EDGE_SOFTWARE;
    reg.overrun_overwrite = 0U;
    EX_CHECK(ADC_RegularConfig(ADC1, &reg));
    EX_CHECK(ADC_SetSamplingTime(ADC1, CH_DIFF_PA0_PA1, SMP_92_5));
    EX_CHECK(ADC_SetSamplingTime(ADC1, CH_VREFINT, SMP_92_5));
    EX_CHECK(ADC_RegularSequenceConfig(ADC1, seq, 2U));

    EX_CHECK(ADC_Enable(ADC1));
    EX_WAIT_FLAG(ADC_Ready(ADC1, &flag), flag, 10U);
}

static void ConvertSequence(uint16_t *diff, uint16_t *vref)
{
    EX_CHECK(ADC_Start(ADC1));
    EX_WAIT(ADC_TryRead(ADC1, diff), 5U); /* rank 1: PA0 - PA1, offset binary */
    EX_WAIT(ADC_TryRead(ADC1, vref), 5U); /* rank 2: VREFINT, single-ended */
}

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nADC_Differential: PA0 - PA1 on ADC1 channel 1 (differential)\r\n");
    AnalogPins();
    AdcInit();

    for (;;)
    {
        uint16_t diff = 0U;
        uint16_t vref = 0U;
        int32_t vref_mv;
        int32_t vdiff_mv;

        ConvertSequence(&diff, &vref); /* ES0431 2.5.9: discarded */
        ConvertSequence(&diff, &vref); /* kept */
        if (vref == 0U)
        {
            Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__); /* no division by 0 */
        }
        vref_mv = (VREFINT_CAL_MV * (int32_t)VREFINT_CAL) / (int32_t)vref;
        vdiff_mv = (((int32_t)diff - DIFF_ZERO) * vref_mv) / DIFF_ZERO;

        Ex_Print("PA0 - PA1 = ");
        Ex_PrintI32(vdiff_mv);
        Ex_Print(" mV (raw ");
        Ex_PrintU32((uint32_t)diff);
        Ex_Print(", VREF+ ");
        Ex_PrintU32((uint32_t)vref_mv);
        Ex_Print(" mV)\r\n");
        Ex_LedToggle();
        Ex_DelayMs(500U);
    }
}
