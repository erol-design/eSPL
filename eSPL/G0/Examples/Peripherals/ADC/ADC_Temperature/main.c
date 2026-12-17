/* SPDX-License-Identifier: MIT */
/* ADC_Temperature: die temperature from the internal sensor (VSENSE, channel 12) once a second,
 * with the factory calibration values and VDDA compensation; hardware oversampling 16x with a
 * 4-bit shift gives a quiet 12-bit result.
 *
 * Factory values (device datasheet, "Temperature sensor / internal voltage reference calibration
 * values"), all measured at VDDA = VREF+ = 3.0 V:
 *   TS_CAL1     0x1FFF75A8  sensor at 30 C
 *   TS_CAL2     0x1FFF75CA  sensor at 130 C
 *   VREFINT_CAL 0x1FFF75AA  VREFINT
 * Calculation:
 *   VDDA = 3000 mV x VREFINT_CAL / VREFINT_DATA
 *   TS3V = TS_DATA x VDDA / 3000 mV          (the reading the sensor would give at VDDA = 3.0 V)
 *   T    = 30 C + (TS3V - TS_CAL1) x (130 C - 30 C) / (TS_CAL2 - TS_CAL1)
 * Not every G0 datasheet lists TS_CAL2. When the TS_CAL2 word is erased (0xFFFF) or not above
 * TS_CAL1 the example says so and uses TS_CAL1 with the datasheet typical slope 2.5 mV/C (less
 * accurate); the method in use is printed with every line.
 *
 * Shows: ADC_InternalChannelsConfig (TSEN and VREFEN, then the start-up wait: caller duty);
 * sampling time 160.5 cycles = 20 us (sensor minimum 5 us, datasheet ts_temp);
 * ADC_OversamplingConfig (ratio 16x, shift 4, all 16 conversions on one start) while the ADC is
 * disabled (ES0548 2.6.4: CFGR2 only with ADEN = 0); software start of a two-channel sequence. */
#include "ex_board.h"

#define TS_CAL1 (*(const volatile uint16_t *)0x1FFF75A8UL)
#define TS_CAL2 (*(const volatile uint16_t *)0x1FFF75CAUL)
#define VREFINT_CAL (*(const volatile uint16_t *)0x1FFF75AAUL)
#define CAL_MV 3000L
#define TS_CAL1_C 30L
#define TS_CAL2_C 130L
#define TS_SLOPE_UV 2500L /* typical average slope, uV per C (datasheet) */

static void AdcInit(void)
{
    ADC_RegularConfigTypeDef reg = {0};
    ADC_ChannelConfigTypeDef ch = {0};
    ADC_OversamplingTypeDef ovs = {0};
    uint8_t flag = 0U;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_ADC));
    EX_CHECK(ADC_CommonClockConfig(ADC1, ADC_CLOCK_SYNC_DIV2, 0U));
    EX_CHECK(ADC_PowerRegulator(ADC1));
    Ex_DelayMs(1U); /* tADCVREG_STUP 20 us max */
    EX_CHECK(ADC_StartCalibration(ADC1));
    EX_WAIT_FLAG(ADC_CalibrationDone(ADC1, &flag), flag, 10U);

    EX_CHECK(ADC_InternalChannelsConfig(ADC1, ADC_INTERNAL_VTS | ADC_INTERNAL_VREFINT));
    Ex_DelayMs(1U); /* sensor start-up (datasheet tSTART 120 us max) */
    reg.resolution = ADC_RES_12BIT;
    reg.align = ADC_ALIGN_RIGHT;
    reg.continuous = 0U;
    reg.ext_edge = ADC_EDGE_SOFTWARE;
    EX_CHECK(ADC_RegularConfig(ADC1, &reg));
    ovs.enable = 1U;
    ovs.ratio = 3U; /* code 3 = 16x: sum up to 16 x 4095, 16 bits */
    ovs.shift = 4U; /* / 16 -> 12-bit average */
    ovs.triggered = 0U;
    EX_CHECK(ADC_OversamplingConfig(ADC1, &ovs));
    ch.mode = ADC_SEQ_FORWARD; /* IN12 (VSENSE) first, then IN13 (VREFINT) */
    ch.mask = (1UL << 12U) | (1UL << 13U);
    EX_WAIT(ADC_ChannelConfig(ADC1, &ch), 10U);
    EX_WAIT_FLAG(ADC_ChannelConfigReady(ADC1, &flag), flag, 10U);
    EX_CHECK(ADC_SamplingConfig(ADC1, 7U, 7U, 0U)); /* code 7 = 160.5 cycles */

    EX_CHECK(ADC_Enable(ADC1));
    EX_WAIT_FLAG(ADC_Ready(ADC1, &flag), flag, 10U);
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
    uint8_t two_point;

    Ex_Init();
    Ex_Print("\r\nADC_Temperature: internal sensor, factory calibration\r\n");
    cal1 = (int32_t)TS_CAL1;
    cal2 = (int32_t)TS_CAL2;
    two_point = ((cal2 != 0xFFFF) && (cal2 > cal1)) ? 1U : 0U;
    Ex_Print("TS_CAL1 ");
    Ex_PrintU32((uint32_t)cal1);
    Ex_Print(", TS_CAL2 ");
    Ex_PrintU32((uint32_t)cal2);
    Ex_Print(", VREFINT_CAL ");
    Ex_PrintU32((uint32_t)VREFINT_CAL);
    Ex_Print((two_point != 0U) ? "\r\n" : "  (TS_CAL2 not usable: one-point method)\r\n");
    AdcInit();

    for (;;)
    {
        uint16_t ts = 0U;
        uint16_t vref = 0U;
        int32_t vdda_mv;
        int32_t t10; /* tenths of C */

        EX_CHECK(ADC_Start(ADC1));
        EX_WAIT(ADC_TryRead(ADC1, &ts), 5U);   /* rank 1: VSENSE, 16 conversions = 0.3 ms */
        EX_WAIT(ADC_TryRead(ADC1, &vref), 5U); /* rank 2: VREFINT */
        if (vref == 0U)
        {
            Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__); /* no division by 0 */
        }
        vdda_mv = (CAL_MV * (int32_t)VREFINT_CAL) / (int32_t)vref;

        if (two_point != 0U)
        {
            /* TS3V x 10 keeps one more digit before the division. */
            int32_t ts3v10 = ((int32_t)ts * vdda_mv * 10) / CAL_MV;

            t10 = (TS_CAL1_C * 10) +
                  (((ts3v10 - (cal1 * 10)) * (TS_CAL2_C - TS_CAL1_C)) / (cal2 - cal1));
        }
        else
        {
            /* Sensor voltage now and at 30 C in units of 100 uV; tenths of C = diff x 1000 /
             * slope in uV. */
            int32_t v_now = ((int32_t)ts * vdda_mv * 10) / 4095;
            int32_t v_cal = (cal1 * CAL_MV * 10) / 4095;

            t10 = (TS_CAL1_C * 10) + (((v_now - v_cal) * 1000) / TS_SLOPE_UV);
        }

        Ex_Print("T = ");
        PrintTenths(t10);
        Ex_Print(" C (TS raw ");
        Ex_PrintU32((uint32_t)ts);
        Ex_Print(", VDDA ");
        Ex_PrintU32((uint32_t)vdda_mv);
        Ex_Print((two_point != 0U) ? " mV, two-point)\r\n" : " mV, one-point)\r\n");
        Ex_LedToggle();
        Ex_DelayMs(1000U);
    }
}
