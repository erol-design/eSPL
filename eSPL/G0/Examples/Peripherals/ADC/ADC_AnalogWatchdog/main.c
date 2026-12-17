/* SPDX-License-Identifier: MIT */
/* ADC_AnalogWatchdog: analog watchdog 1 (AWD1) watches PA0 (Arduino A0) against the window
 * 1241..2482 (about 1.0 V .. 2.0 V at VDDA = 3.3 V). The LED is on while PA0 is outside the
 * window; every change of state is printed with the voltage.
 *
 * The comparison against the window is done by the ADC hardware for every conversion; the
 * program only reads the AWD1 flag. Continuous conversion with WAIT = 1: the next conversion
 * starts only after DR has been read, so no conversion is lost and OVR cannot occur, and the
 * AWD1 flag read before DR always belongs to the conversion just completed.
 *
 * The driver has no ADC interrupt-enable API (ADC_IER), so the AWD1 flag is polled; with an
 * interrupt the same flag handling would move into ADC1_COMP_IRQHandler.
 *
 * Shows: ADC_Awd1Config single-channel mode (AWD1SGL = 1, AWD1CH = 0) with the ADC disabled;
 * ES0548 2.6.3 (AWD1 misses a non-first channel in single conversion mode): one-channel continuous
 * sequence, which the driver accepts; ADC_LowPowerConfig(WAIT = 1) after ADC_RegularConfig (which
 * writes WAIT = 0); ADC_ClearFlags for AWD1 (W1C); DR read instead of an EOC clear (ES0548
 * 2.6.1). */
#include "ex_board.h"

#define AWD_LOW 1241U  /* 1.0 V x 4095 / 3.3 V */
#define AWD_HIGH 2482U /* 2.0 V x 4095 / 3.3 V */
#define VDDA_MV 3300U  /* nominal; Basic/ex_adc.c measures it with VREFINT */

static void AdcInit(void)
{
    GPIO_InitTypeDef pin;
    ADC_RegularConfigTypeDef reg = {0};
    ADC_ChannelConfigTypeDef ch = {0};
    ADC_Awd1ConfigTypeDef awd = {0};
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
    reg.continuous = 1U;
    reg.ext_edge = ADC_EDGE_SOFTWARE;
    EX_CHECK(ADC_RegularConfig(ADC1, &reg));
    EX_CHECK(ADC_LowPowerConfig(ADC1, 0U, 1U, 0U)); /* WAIT = 1 */
    ch.mode = ADC_SEQ_FORWARD;
    ch.mask = 1UL << 0U;
    EX_WAIT(ADC_ChannelConfig(ADC1, &ch), 10U);
    EX_WAIT_FLAG(ADC_ChannelConfigReady(ADC1, &flag), flag, 10U);
    EX_CHECK(ADC_SamplingConfig(ADC1, 5U, 5U, 0U));

    awd.low = (uint16_t)AWD_LOW;
    awd.high = (uint16_t)AWD_HIGH;
    awd.enable = 1U;
    awd.single = 1U;
    awd.channel = 0U;
    EX_CHECK(ADC_Awd1Config(ADC1, &awd));

    EX_CHECK(ADC_Enable(ADC1));
    EX_WAIT_FLAG(ADC_Ready(ADC1, &flag), flag, 10U);
}

int main(void)
{
    uint8_t shown = 2U; /* neither 0 nor 1: the first state is always printed */

    Ex_Init();
    Ex_Print("\r\nADC_AnalogWatchdog: PA0 window 1.0 V .. 2.0 V (AWD1)\r\n");
    AdcInit();
    EX_CHECK(ADC_Start(ADC1));

    for (;;)
    {
        uint32_t flags = 0U;
        uint32_t t0 = Ex_Millis();
        uint16_t value = 0U;
        uint8_t outside;

        /* Wait for the end of conversion; with WAIT = 1 the ADC then pauses until DR is read. */
        do
        {
            EX_CHECK(ADC_GetFlags(ADC1, &flags));
            if (Ex_Expired(t0, 5U) != 0U)
            {
                Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
            }
        } while ((flags & ADC_ISR_EOC) == 0U);
        outside = ((flags & ADC_ISR_AWD1) != 0U) ? 1U : 0U;
        if (outside != 0U)
        {
            EX_CHECK(ADC_ClearFlags(ADC1, ADC_ISR_AWD1));
        }
        EX_CHECK(ADC_TryRead(ADC1, &value)); /* EOC is set: OK; also starts the next one */

        if (outside != shown)
        {
            shown = outside;
            Ex_Led(outside);
            Ex_Print((outside != 0U) ? "OUTSIDE window: PA0 " : "inside window:  PA0 ");
            Ex_PrintU32(((uint32_t)value * VDDA_MV) / 4095U);
            Ex_Print(" mV (raw ");
            Ex_PrintU32((uint32_t)value);
            Ex_Print(")\r\n");
        }
    }
}
