/* SPDX-License-Identifier: MIT */
/* OPAMP_Pga: an internal analog chain without wiring: DAC3 channel 2 -> OPAMP3 non-inverting input
 * (VP_SEL 3) -> OPAMP3 programmable gain -> internal output -> ADC2 channel 18. First OPAMP3 is
 * offset-calibrated by software (user trim), then the program measures the same DAC level in
 * follower mode and with PGA gain 2, 4, 8 and 16 and prints the measured gain every 2 s.
 *
 * Calibration (RM0440 25.3.7 / contract Docs/v0.11_OPAMP_CONTRACT.md), normal mode only (OPAHSM
 * = 0; the high-speed pair is needed only if high-speed mode is used): follower, OPAINTOEN = 0
 * because CALOUT is a valid indicator only with the output on its pin (OPAMP3 VOUT = PB1, free on
 * the NUCLEO board; it toggles during calibration, the load must stay below 500 uA).
 *   N pair (CALSEL 11): TRIMOFFSETN 0, 1, 2, ... with TRIMOFFSETP at the factory value, wait
 *   tOFFTRIM (2 ms max, datasheet) after each write, first code where CALOUT changes = N trim;
 *   P pair (CALSEL 01): the same on TRIMOFFSETP with the N trim found. 32 codes x 2 ms = at most
 *   64 ms per pair. No change over all 32 codes is a calibration failure and stops the program
 *   (the factory trim is not silently kept). Bench reference: OPAMP3 on NUCLEO-G431RB (HwTest T25):
 *   factory P 18 / N 18, found P 17 / N 18.
 * Measurement: DAC3_CH2 code 200 (about 0.16 V); x16 -> about 2.5 V, still inside the OPAMP
 * output range. ADC clock adc_hclk / 4 = 4 MHz (HCLK 16 MHz), sampling 92.5 cycles, 16x
 * oversampling with shift 4; DAC, OPAMP and ADC share VREF+, so the gain is a plain code ratio.
 *
 * Why OPAMP3 and not OPAMP1: OPAMP1 VOUT is PA2 (console TX), so OPAMP1 cannot be calibrated
 * through its pin on this board, and OPAMP1 VINM0 is PA3 (console RX): ES0431 2.7.1 (fast edges
 * on the VINM0 pin are amplified in non-inverting PGA mode). OPAMP3 VINM0 is PB2, left static
 * (reset state, analog) here.
 *
 * Shows: SYSCFG clock (OPAMP has no own clock bit); OPAMP_Config only with OPAEN = 0 (disable,
 * configure, enable, wait the start-up time); OPAMP_Config keeps USERTRIM and the trims, so the
 * calibrated trim survives the switch from the calibration set-up to PGA mode; the calibration
 * step order (Enter -> SetUserTrim + wait + CalibrationOutput -> Select -> ... -> Exit); ADC2
 * reading the OPAMP3 internal output (ADC2_IN18, RM0440 Table 204). Errata ES0431 2.5.9: each
 * reading converts twice and keeps the second result (the reconfiguration takes > 1 ms). */
#include "ex_board.h"

#if defined(OPAMP3) && defined(DAC3)

#define VP_SEL_DAC3_CH2 3U /* OPAMP3: VP_SEL 3 = DAC3_CH2 */
#define CH_OPAMP3_INT 18U  /* ADC2_IN18 = OPAMP3 internal output */
#define SMP_92_5 5U
#define DAC_LEVEL 200U
#define CAL_NOT_FOUND 0xFFU

static void PinsInit(void)
{
    GPIO_InitTypeDef pin;

    EX_CHECK(RCC_GpioClockEnable(GPIOB));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << 1U; /* PB1: OPAMP3 VOUT during calibration, nothing else drives it */
    pin.mode = (uint32_t)GPIO_MODE_ANALOG;
    pin.pull = (uint32_t)GPIO_NO_PULL;
    EX_CHECK(GPIO_Init(GPIOB, &pin));
}

static void DacInit(void)
{
    DAC_ChannelConfigTypeDef cfg;
    uint8_t ready = 0U;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DAC3));
    EX_CHECK(DAC_SetHighFrequencyMode(DAC3, SystemCoreClock));
    cfg.trigger_enable = 0U;
    cfg.trigger_sel = 0U;
    cfg.mode = DAC_MODE_INT_UNBUFFERED; /* DAC3: internal only, no buffer */
    cfg.dma_enable = 0U;
    cfg.dma_underrun_irq = 0U;
    EX_CHECK(DAC_ChannelConfig(DAC3, DAC_CHANNEL_2, &cfg));
    EX_CHECK(DAC_Enable(DAC3, DAC_CHANNEL_2));
    EX_WAIT_FLAG(DAC_Ready(DAC3, DAC_CHANNEL_2, &ready), ready, 5U);
    EX_CHECK(DAC_WriteData(DAC3, DAC_CHANNEL_2, DAC_ALIGN_12R, DAC_LEVEL));
}

/* Disable -> configure -> enable -> start-up wait (OPAMP_Config needs OPAEN = 0). */
static void OpampSetup(uint8_t mode, uint8_t gain, uint8_t internal)
{
    OPAMP_ConfigTypeDef cfg;

    EX_CHECK(OPAMP_Disable(OPAMP3));
    cfg.mode = mode;
    cfg.vp_sel = VP_SEL_DAC3_CH2;
    cfg.vm_sel = 0U;
    cfg.pga_gain = (mode == OPAMP_MODE_PGA) ? gain : 0U;
    cfg.pga_topology = OPAMP_PGA_INTERNAL; /* code 0: also valid outside PGA mode */
    cfg.internal_output = internal;
    cfg.high_speed = 0U;
    EX_CHECK(OPAMP_Config(OPAMP3, &cfg));
    EX_CHECK(OPAMP_Enable(OPAMP3));
    Ex_DelayMs(1U); /* tWAKEUP 6 us max (datasheet) */
}

/* Scans one trim field upward; returns the first code where CALOUT changes, or CAL_NOT_FOUND. */
static uint32_t ScanTrim(uint8_t scan_n, uint32_t other)
{
    uint32_t t;
    uint8_t first = 0U;

    for (t = 0U; t <= OPAMP_TRIM_MAX; t++)
    {
        uint8_t out = 0U;

        if (scan_n != 0U)
        {
            EX_CHECK(OPAMP_SetUserTrim(OPAMP3, other, t));
        }
        else
        {
            EX_CHECK(OPAMP_SetUserTrim(OPAMP3, t, other));
        }
        Ex_DelayMs(3U); /* > tOFFTRIM 2 ms (1 ms tick: Ex_DelayMs waits ms .. ms + 1) */
        EX_CHECK(OPAMP_CalibrationOutput(OPAMP3, &out));
        if (t == 0U)
        {
            first = out; /* RM0440 25.3.7: expected 1, changes to 0 at the trim point */
        }
        else if (out != first)
        {
            return t;
        }
        else
        {
            /* not yet switched */
        }
    }
    return CAL_NOT_FOUND;
}

static void Calibrate(void)
{
    uint32_t fac_p = 0U;
    uint32_t fac_n = 0U;
    uint32_t trim_p;
    uint32_t trim_n;

    OpampSetup(OPAMP_MODE_FOLLOWER, 0U, 0U);         /* OPAINTOEN = 0: CALOUT valid, VOUT on PB1 */
    EX_CHECK(OPAMP_GetTrim(OPAMP3, &fac_p, &fac_n)); /* factory values (USERTRIM = 0) */
    EX_CHECK(OPAMP_CalibrationEnter(OPAMP3, OPAMP_CAL_PAIR_N));
    trim_n = ScanTrim(1U, fac_p);
    if (trim_n == CAL_NOT_FOUND)
    {
        EX_CHECK(OPAMP_CalibrationExit(OPAMP3));
        Ex_Print("calibration failed: no CALOUT change on the N pair\r\n");
        Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__);
    }
    EX_CHECK(OPAMP_CalibrationSelect(OPAMP3, OPAMP_CAL_PAIR_P));
    trim_p = ScanTrim(0U, trim_n);
    EX_CHECK(OPAMP_CalibrationExit(OPAMP3)); /* USERTRIM and trims kept */
    if (trim_p == CAL_NOT_FOUND)
    {
        Ex_Print("calibration failed: no CALOUT change on the P pair\r\n");
        Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__);
    }
    EX_CHECK(OPAMP_SetUserTrim(OPAMP3, trim_p, trim_n)); /* final pair of user trims */
    Ex_Print("OPAMP3 trim P factory ");
    Ex_PrintU32(fac_p);
    Ex_Print(" -> user ");
    Ex_PrintU32(trim_p);
    Ex_Print(", N factory ");
    Ex_PrintU32(fac_n);
    Ex_Print(" -> user ");
    Ex_PrintU32(trim_n);
    Ex_Print("\r\n");
}

static void AdcInit(void)
{
    static const uint8_t seq[1] = {CH_OPAMP3_INT};
    ADC_RegularConfigTypeDef reg;
    ADC_OversamplingTypeDef ovs;
    uint8_t flag = 0U;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_ADC12));
    EX_CHECK(ADC_CommonClockConfig(ADC2, ADC_CLOCK_SYNC_DIV4, 0U)); /* ADC12 common block */
    EX_CHECK(ADC_PowerRegulator(ADC2));
    Ex_DelayMs(1U); /* tADCVREG_STUP */
    EX_CHECK(ADC_StartCalibration(ADC2));
    EX_WAIT_FLAG(ADC_CalibrationDone(ADC2, &flag), flag, 10U);
    Ex_DelayMs(1U); /* >= 4 ADC clocks before ADEN */
    reg.resolution = ADC_RES_12BIT;
    reg.align = ADC_ALIGN_RIGHT;
    reg.continuous = 0U;
    reg.disc_count = 0U;
    reg.ext_sel = 0U;
    reg.ext_edge = ADC_EDGE_SOFTWARE;
    reg.overrun_overwrite = 0U;
    EX_CHECK(ADC_RegularConfig(ADC2, &reg));
    ovs.enable = 1U;
    ovs.ratio = 3U; /* 16x */
    ovs.shift = 4U; /* 12-bit average */
    ovs.triggered = 0U;
    EX_CHECK(ADC_OversamplingConfig(ADC2, &ovs));
    EX_CHECK(ADC_SetSamplingTime(ADC2, CH_OPAMP3_INT, SMP_92_5));
    EX_CHECK(ADC_RegularSequenceConfig(ADC2, seq, 1U));
    EX_CHECK(ADC_Enable(ADC2));
    EX_WAIT_FLAG(ADC_Ready(ADC2, &flag), flag, 10U);
}

/* Two conversions, the first discarded (ES0431 2.5.9). */
static uint32_t ReadOutput(void)
{
    uint16_t v = 0U;
    uint32_t k;

    for (k = 0U; k < 2U; k++)
    {
        EX_CHECK(ADC_Start(ADC2));
        EX_WAIT(ADC_TryRead(ADC2, &v), 5U);
    }
    return (uint32_t)v;
}

int main(void)
{
    static const uint8_t gains[4] = {OPAMP_PGA_GAIN_2, OPAMP_PGA_GAIN_4, OPAMP_PGA_GAIN_8,
                                     OPAMP_PGA_GAIN_16};
    static const uint32_t nominal[4] = {2U, 4U, 8U, 16U};

    Ex_Init();
    Ex_Print("\r\nOPAMP_Pga: DAC3_CH2 -> OPAMP3 PGA -> ADC2_IN18 (internal)\r\n");
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_SYSCFG)); /* OPAMP has no own clock bit */
    PinsInit();
    DacInit();
    Calibrate();
    AdcInit();

    for (;;)
    {
        uint32_t v1;
        uint32_t i;

        OpampSetup(OPAMP_MODE_FOLLOWER, 0U, 1U); /* internal output: PB1 released */
        v1 = ReadOutput();
        Ex_Print("follower: ");
        Ex_PrintU32(v1);
        Ex_Print(" (DAC code ");
        Ex_PrintU32(DAC_LEVEL);
        Ex_Print(")\r\n");
        if (v1 == 0U)
        {
            Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__); /* chain broken: no division by 0 */
        }
        for (i = 0U; i < 4U; i++)
        {
            uint32_t v;

            OpampSetup(OPAMP_MODE_PGA, gains[i], 1U);
            v = ReadOutput();
            Ex_Print("PGA x");
            Ex_PrintU32(nominal[i]);
            Ex_Print(": ");
            Ex_PrintU32(v);
            Ex_Print(", measured gain x1000 = ");
            Ex_PrintU32((v * 1000U) / v1);
            Ex_Print("\r\n");
        }
        Ex_LedToggle();
        Ex_DelayMs(2000U);
    }
}

#else /* no OPAMP3 / DAC3 on this SKU */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nOPAMP_Pga: needs a SKU with OPAMP3 and DAC3 (NUCLEO-G431RB)\r\n");
    for (;;)
    {
    }
}

#endif
