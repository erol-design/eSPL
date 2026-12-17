/* SPDX-License-Identifier: MIT */
/* TIM_InputCapture: measures frequency and duty cycle of a PWM signal with two capture channels
 * of TIM3, and generates that signal itself with TIM1 so the board tests itself.
 *
 *   TIM1 CH1  PA8 (AF6)  PWM 1 kHz, duty stepped 10 % .. 90 % every second (the signal)
 *   TIM3 CH1  PA6 (AF2)  capture on the rising edge  -> period (two consecutive captures)
 *   TIM3 CH2  PA7 (AF2)  capture on the falling edge -> high time (falling - rising)
 *   Wiring: PA8 (D7) to PA6 (D12) and to PA7 (D11).
 *
 * TIM3 runs free (PSC 0, ARR 0xFFFF) at the APB1 timer clock (16 MHz after reset): resolution
 * 62.5 ns. Differences are taken modulo 65536 in the counter domain, so one counter wrap between
 * two captures is harmless; the longest measurable period is 65535 counts (4.1 ms, lowest
 * frequency 245 Hz). A slower signal would wrap more than once: choose PSC so that the longest
 * period fits one counter period (TIM_GetCapture caller duty, CCL-2 ZMN-06).
 * TIM1 runs at the APB2 timer clock: PSC = clock / 1 MHz - 1, ARR 999 -> 1 kHz, CCR = permille.
 * Shows: the eSPL capture channel always takes its own pin (CCxS = 01) and the G4 driver has no
 * slave-mode (reset on TI1) API, so the period comes from two rising-edge captures and the high
 * time from a second channel on a second pin; TIM_GetCapture returns WOULD_BLOCK until a new
 * capture (EX_WAIT bounds the wait) and SPL_ERR_HW on an overcapture (fatal here: visible); the
 * stale capture flags are cleared before each measurement; reading CCRx clears CCxIF. TIM1 is an
 * advanced timer: no output without MOE (TIM_MainOutputEnable). */
#include "ex_board.h"

#define PWM_HZ 1000UL
#define PWM_COUNTER_HZ 1000000UL /* TIM1 counter clock: 1000 counts per period */
#define CAPTURE_TIMEOUT_MS 10U   /* ten signal periods */
#define CAPTURE_MASK 0xFFFFU     /* 16-bit TIM3 counter */

static void PrintPermille(uint32_t permille)
{
    Ex_PrintU32(permille / 10U);
    Ex_Print(".");
    Ex_PrintU32(permille % 10U);
    Ex_Print(" %");
}

static void PinsInit(void)
{
    GPIO_InitTypeDef pin;

    EX_CHECK(RCC_GpioClockEnable(GPIOA));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << 8U; /* PA8 = TIM1_CH1 */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_MEDIUM;
    pin.pull = (uint32_t)GPIO_NO_PULL;
    pin.alternate = 6U;
    EX_CHECK(GPIO_Init(GPIOA, &pin));

    GPIO_StructInit(&pin);
    pin.pins = (1UL << 6U) | (1UL << 7U); /* PA6 = TIM3_CH1, PA7 = TIM3_CH2 */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_LOW;
    pin.pull = (uint32_t)GPIO_PULL_DOWN; /* defined low level when the wire is missing */
    pin.alternate = 2U;
    EX_CHECK(GPIO_Init(GPIOA, &pin));
}

static void GeneratorInit(uint32_t tim_hz)
{
    TIM_BaseInitTypeDef base;
    TIM_OCInitTypeDef oc;
    TIM_BreakDeadTimeInitTypeDef bdt = {0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_TIM1));
    base.prescaler = (tim_hz / PWM_COUNTER_HZ) - 1U;
    base.period = (PWM_COUNTER_HZ / PWM_HZ) - 1U;
    base.auto_reload_preload = 1U;
    EX_CHECK(TIM_BaseInit(TIM1, &base));
    oc.mode = (uint32_t)TIM_OC_PWM1;
    oc.compare = 100U;
    oc.inverted = 0U;
    oc.preload = 1U; /* duty changes take effect at the next period */
    EX_CHECK(TIM_OutputCompareInit(TIM1, 1U, &oc));
    EX_CHECK(TIM_GenerateUpdate(TIM1)); /* loads PSC / ARR / CCR1 */
    EX_CHECK(TIM_ChannelEnable(TIM1, 1U, 1U));
    /* TIM1 is an advanced timer: no output without MOE. Driver order: TIM_BreakDeadTimeInit is
     * the first BDTR write after reset, before TIM_MainOutputEnable. Here it writes the reset
     * image (no break, no dead time, LOCK 0); see TIM_ComplementaryPwm for a real use. */
    EX_CHECK(TIM_BreakDeadTimeInit(TIM1, &bdt));
    EX_CHECK(TIM_MainOutputEnable(TIM1, 1U));
    EX_CHECK(TIM_Enable(TIM1, 1U));
}

static void CaptureInit(void)
{
    TIM_BaseInitTypeDef base;
    TIM_ICInitTypeDef ic;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_TIM3));
    base.prescaler = 0U;
    base.period = CAPTURE_MASK; /* free running: differences modulo 65536 */
    base.auto_reload_preload = 0U;
    EX_CHECK(TIM_BaseInit(TIM3, &base));

    ic.falling_edge = 0U; /* CH1: rising edge */
    ic.filter = 0U;       /* clean on-board signal: no filter, no added delay */
    ic.prescaler = 0U;    /* every edge */
    EX_CHECK(TIM_InputCaptureInit(TIM3, 1U, &ic));
    ic.falling_edge = 1U; /* CH2: falling edge */
    EX_CHECK(TIM_InputCaptureInit(TIM3, 2U, &ic));

    EX_CHECK(TIM_ChannelEnable(TIM3, 1U, 1U));
    EX_CHECK(TIM_ChannelEnable(TIM3, 2U, 1U));
    EX_CHECK(TIM_GenerateUpdate(TIM3));
    EX_CHECK(TIM_Enable(TIM3, 1U));
}

/* One period (rising -> rising) and the high time inside it (rising -> falling), in counts.
 * The main loop polls fast compared with the 100 us shortest high time of the signal, so the
 * sequence below catches the edges in order; a missed edge shows as a high time >= period. */
static void Measure(uint32_t *period, uint32_t *high)
{
    uint32_t rise1 = 0U;
    uint32_t fall = 0U;
    uint32_t rise2 = 0U;

    /* Flags of earlier edges (and overcaptures while the console printed) are stale. */
    EX_CHECK(TIM_ClearFlags(TIM3, TIM_FLAG_CC1 | TIM_FLAG_CC2 | TIM_FLAG_CC1_OVERCAPTURE |
                                      TIM_FLAG_CC2_OVERCAPTURE));
    EX_WAIT(TIM_GetCapture(TIM3, 1U, &rise1), CAPTURE_TIMEOUT_MS);
    /* A falling edge captured before this rising edge belongs to the previous period. */
    EX_CHECK(TIM_ClearFlags(TIM3, TIM_FLAG_CC2 | TIM_FLAG_CC2_OVERCAPTURE));
    EX_WAIT(TIM_GetCapture(TIM3, 2U, &fall), CAPTURE_TIMEOUT_MS);
    EX_WAIT(TIM_GetCapture(TIM3, 1U, &rise2), CAPTURE_TIMEOUT_MS);
    *period = (rise2 - rise1) & CAPTURE_MASK;
    *high = (fall - rise1) & CAPTURE_MASK;
}

int main(void)
{
    RCC_ClocksTypeDef clocks;
    uint32_t duty_set = 100U; /* permille */
    uint8_t all_ok = 1U;

    Ex_Init();
    Ex_Print("\r\nTIM_InputCapture: TIM1 PWM on PA8 measured by TIM3 on PA6 / PA7\r\n");
    EX_CHECK(RCC_GetClocks(EX_HSE_HZ, &clocks));
    PinsInit();
    GeneratorInit(clocks.tim_apb2_hz);
    CaptureInit();

    for (;;)
    {
        uint32_t period = 0U;
        uint32_t high = 0U;
        uint32_t hz = 0U;
        uint32_t duty = 0U;
        uint8_t ok = 0U;

        EX_CHECK(TIM_SetCompare(TIM1, 1U, duty_set)); /* 1000 counts per period: CCR = permille */
        Ex_DelayMs(20U);                              /* let the new duty settle */
        Measure(&period, &high);

        if ((period != 0U) && (high < period))
        {
            hz = clocks.tim_apb1_hz / period;
            duty = (high * 1000U) / period;
            /* Tolerance: 1 % of the frequency, 1 % absolute duty. */
            ok = ((hz >= ((PWM_HZ * 99U) / 100U)) && (hz <= ((PWM_HZ * 101U) / 100U)) &&
                  (duty + 10U >= duty_set) && (duty <= duty_set + 10U))
                     ? 1U
                     : 0U;
        }
        if (ok == 0U)
        {
            all_ok = 0U;
        }

        Ex_Print("set ");
        PrintPermille(duty_set);
        Ex_Print("  period ");
        Ex_PrintU32(period);
        Ex_Print(" counts, f = ");
        Ex_PrintU32(hz);
        Ex_Print(" Hz, duty = ");
        PrintPermille(duty);
        Ex_Print((ok != 0U) ? "  OK\r\n" : "  FAILED\r\n");

        duty_set = (duty_set >= 900U) ? 100U : (duty_set + 100U);
        if (all_ok != 0U)
        {
            Ex_LedToggle(); /* blinking = every measurement OK */
        }
        else
        {
            Ex_Led(1U); /* steady on = a measurement failed */
        }
        Ex_DelayMs(1000U);
    }
}
