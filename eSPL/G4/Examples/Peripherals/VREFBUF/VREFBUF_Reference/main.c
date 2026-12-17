/* SPDX-License-Identifier: MIT */
/* VREFBUF_Reference: the internal voltage reference buffer and the VREF+ pin, checked with the
 * ADC: VREF+ = 3000 mV x VREFINT_CAL / VREFINT_DATA (VREFINT_CAL measured at VREF+ = 3.0 V).
 *
 * BOARD RULE (NUCLEO-G431RB / G474RE / G491RE, MB1367, UM2505 6.6.3): VREF+ is always driven by
 * the board. Jumper JP8 selects the source: [1-2] (default) TL1431 shunt reference 3.25 V,
 * [2-3] VDD. VREFBUF in INTERNAL mode would drive the pin against that source, and OFF_PULLDOWN
 * would load it. Therefore the default build (EX_VREFBUF_JP8_REMOVED = 0) does only what leaves
 * the pin alone:
 *   - VREFBUF stays in its reset mode EXTERNAL (ENVR = 0, HIZ = 1: buffer off, pin is an input);
 *   - VREFBUF_SetScale with ENVR = 0 (allowed by RM0440 23.4.1; the buffer does not drive the
 *     pin) for each scale, and VREFBUF_GetTrim shows the factory trim the hardware reloads for it;
 *   - VREFBUF_ReadyStatus returns SPL_ERR_STATE (ENVR = 0: never ready), printed as expected;
 *   - the ADC measures the board VREF+ once a second (about 3250 mV with JP8 [1-2], VDD with
 *     [2-3]).
 * Rebuild with -DEX_VREFBUF_JP8_REMOVED=1 ONLY after removing JP8 (VREF+ is then left with its
 * board decoupling capacitors alone): the program then switches the buffer to INTERNAL with the
 * 2.048 V and 2.5 V scales, five seconds each, and measures VREF+ (datasheet VREFBUF_OUT typ
 * 2.048 V / 2.5 V). Never use that build with JP8 fitted. With JP8 removed and the buffer off,
 * VREF+ floats: the ADC is never used without the buffer in that build.
 *
 * Shows: SYSCFG clock (VREFBUF has no own clock bit); VREFBUF_SetScale only with the buffer off
 * (EXTERNAL), then VREFBUF_SetMode(INTERNAL) and a bounded poll of VREFBUF_ReadyStatus (BUSY
 * until VRR = 1, any other status fatal); the ADC disabled during a reference change and
 * recalibrated afterwards (the calibration is done against the reference in use); minimum VDDA
 * per scale (datasheet: 2.5 V scale needs VDDA >= 2.8 V; the board runs at 3.3 V).
 * Errata ES0430 2.8.1 (G47x/G48x only): GPIO toggling on PB10/PB11/PB13/PB14/PD14 disturbs VREF+
 * in INTERNAL mode; this example does not use those pins.
 * Clock: HCLK 16 MHz, ADC clock 4 MHz, VREFINT sampled 640.5 cycles (160 us > 4 us minimum),
 * 16 conversions averaged. */
#include "ex_board.h"

#ifndef EX_VREFBUF_JP8_REMOVED
#define EX_VREFBUF_JP8_REMOVED 0
#endif

#if defined(VREFBUF)

#define VREFINT_CAL (*(const volatile uint16_t *)0x1FFF75AAUL)
#define VREFINT_CAL_MV 3000UL
#define CH_VREFINT 18U
#define SMP_640_5 7U

/* ADC calibration with the ADC disabled, then enable. */
static void AdcCalibrateAndEnable(void)
{
    uint8_t flag = 0U;

    EX_CHECK(ADC_StartCalibration(ADC1));
    EX_WAIT_FLAG(ADC_CalibrationDone(ADC1, &flag), flag, 10U);
    Ex_DelayMs(1U); /* >= 4 ADC clocks before ADEN */
    EX_CHECK(ADC_Enable(ADC1));
    EX_WAIT_FLAG(ADC_Ready(ADC1, &flag), flag, 10U);
}

static void AdcInit(void)
{
    static const uint8_t seq[1] = {CH_VREFINT};
    ADC_RegularConfigTypeDef reg;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_ADC12));
    EX_CHECK(ADC_CommonClockConfig(ADC1, ADC_CLOCK_SYNC_DIV4, 0U));
    EX_CHECK(ADC_InternalChannelsConfig(ADC1, ADC_INTERNAL_VREFINT));
    EX_CHECK(ADC_PowerRegulator(ADC1));
    Ex_DelayMs(1U); /* tADCVREG_STUP and VREFINT start-up */
    reg.resolution = ADC_RES_12BIT;
    reg.align = ADC_ALIGN_RIGHT;
    reg.continuous = 0U;
    reg.disc_count = 0U;
    reg.ext_sel = 0U;
    reg.ext_edge = ADC_EDGE_SOFTWARE;
    reg.overrun_overwrite = 0U;
    EX_CHECK(ADC_RegularConfig(ADC1, &reg));
    EX_CHECK(ADC_SetSamplingTime(ADC1, CH_VREFINT, SMP_640_5));
    EX_CHECK(ADC_RegularSequenceConfig(ADC1, seq, 1U));
}

/* 1 discarded (ES0431 2.5.9) + 16 averaged VREFINT conversions -> VREF+ in mV. */
static uint32_t MeasureVrefPlus(void)
{
    uint32_t sum = 0U;
    uint32_t i;
    uint16_t v = 0U;

    EX_CHECK(ADC_Start(ADC1));
    EX_WAIT(ADC_TryRead(ADC1, &v), 5U);
    for (i = 0U; i < 16U; i++)
    {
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
    Ex_Print(" mV (expected about ");
    Ex_PrintU32(expected_mv);
    Ex_Print(" mV)\r\n");
}

#if EX_VREFBUF_JP8_REMOVED
static void AdcDisable(void)
{
    uint8_t flag = 0U;

    EX_CHECK(ADC_StopRegular(ADC1)); /* nothing runs in single mode: OK without a write */
    EX_WAIT_FLAG(ADC_RegularStopped(ADC1, &flag), flag, 10U);
    EX_CHECK(ADC_Disable(ADC1));
    EX_WAIT_FLAG(ADC_Disabled(ADC1, &flag), flag, 10U);
}

static void UseScale(uint32_t scale)
{
    AdcDisable();
    EX_CHECK(VREFBUF_SetMode(VREFBUF_MODE_EXTERNAL)); /* buffer off: VRS may change */
    EX_CHECK(VREFBUF_SetScale(scale));
    EX_CHECK(VREFBUF_SetMode(VREFBUF_MODE_INTERNAL)); /* JP8 removed: no other source on VREF+ */
    EX_WAIT(VREFBUF_ReadyStatus(), 10U);              /* BUSY until VRR = 1; STATE would be fatal */
    AdcCalibrateAndEnable();
}
#else
/* Safe demonstration: scale and trim with the buffer off, ReadyStatus in EXTERNAL mode. */
static void ShowScalesBufferOff(void)
{
    static const char *const names[3] = {"2.048 V", "2.5 V  ", "2.9 V  "};
    static const uint32_t scales[3] = {VREFBUF_SCALE_2V048, VREFBUF_SCALE_2V5, VREFBUF_SCALE_2V9};
    SPL_Status st;
    uint32_t i;

    for (i = 0U; i < 3U; i++)
    {
        uint32_t trim = 0U;

        EX_CHECK(VREFBUF_SetScale(scales[i])); /* ENVR = 0: the pin is not driven */
        EX_CHECK(VREFBUF_GetTrim(&trim));
        Ex_Print("scale ");
        Ex_Print(names[i]);
        Ex_Print(": factory trim ");
        Ex_PrintU32(trim);
        Ex_Print(" (buffer off)\r\n");
    }
    EX_CHECK(VREFBUF_SetScale(VREFBUF_SCALE_2V048)); /* back to the reset scale */
    st = VREFBUF_ReadyStatus();
    if (st != SPL_ERR_STATE)
    {
        Ex_Fatal(st, (uint32_t)__LINE__); /* EXTERNAL mode must never report ready */
    }
    Ex_Print("VREFBUF_ReadyStatus: SPL_ERR_STATE (EXTERNAL mode, never ready), as expected\r\n");
}
#endif

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nVREFBUF_Reference: VREFBUF and VREF+, checked with VREFINT\r\n");
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_SYSCFG)); /* VREFBUF has no own clock bit */
    AdcInit();

#if EX_VREFBUF_JP8_REMOVED
    Ex_Print("EX_VREFBUF_JP8_REMOVED = 1: JP8 must be removed (VREF+ not driven by the board)\r\n");
    for (;;)
    {
        uint32_t i;

        UseScale(VREFBUF_SCALE_2V048);
        for (i = 0U; i < 5U; i++)
        {
            Report("VREFBUF 2.048 V", 2048U);
            Ex_DelayMs(1000U);
        }
        UseScale(VREFBUF_SCALE_2V5);
        for (i = 0U; i < 5U; i++)
        {
            Report("VREFBUF 2.5 V  ", 2500U);
            Ex_DelayMs(1000U);
        }
        Ex_LedToggle();
    }
#else
    ShowScalesBufferOff();
    AdcCalibrateAndEnable(); /* VREFBUF off: the board drives VREF+ */
    Ex_Print("VREF+ is driven by the board (JP8): VREFBUF stays EXTERNAL.\r\n"
             "Rebuild with -DEX_VREFBUF_JP8_REMOVED=1 only after removing JP8.\r\n");
    for (;;)
    {
        Report("board VREF+    ", 3250U); /* JP8 [1-2] TL1431; [2-3] gives VDD */
        Ex_LedToggle();
        Ex_DelayMs(1000U);
    }
#endif
}

#else /* no VREFBUF on this SKU (G411xB, G414) */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nVREFBUF_Reference: needs a SKU with VREFBUF (NUCLEO-G431RB)\r\n");
    for (;;)
    {
    }
}

#endif
