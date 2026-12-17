/* SPDX-License-Identifier: MIT */
/* TIM_InputCapture: measures frequency and duty cycle of a PWM signal with two capture channels
 * of TIM3, and generates that signal itself with TIM1 so the board tests itself.
 *
 *   TIM1 CH1  PA8 (AF2)  PWM 1 kHz, duty stepped 10 % .. 90 % every second (the signal)
 *   TIM3 CH1  PA6 (AF1)  capture on the rising edge  -> period     (slave reset on TI1FP1)
 *   TIM3 CH2  PA7 (AF1)  capture on the falling edge -> high time
 *   Wiring: PA8 (D7) to PA6 (D12) and to PA7 (D11).
 *
 * TIM3 counts at the timer clock (16 MHz after reset, PSC 0): resolution 62.5 ns, lowest
 * measurable frequency 16 MHz / 65536 = 245 Hz. The slave controller resets the counter on every
 * rising edge, so CCR1 is the period and CCR2 the high time of the same period.
 * Shows: the eSPL capture channel always takes its own pin (CCxS = 01), so the "PWM input"
 * pair needs the signal on two pins; TIM_GetCapture returns WOULD_BLOCK until a new capture and
 * SPL_ERR_HW on an overcapture, so the stale flags are cleared before each measurement (caller
 * duty); PSC / ARR computed from RCC_GetClocks; TIM1 outputs need MOE (TIM_MainOutputEnable). */
#include "ex_board.h"

#define PWM_HZ 1000UL
#define PWM_COUNTER_HZ 1000000UL /* TIM1 counter clock: 1000 counts per period */
#define CAPTURE_TIMEOUT_MS 10U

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
    pin.speed = (uint32_t)GPIO_SPEED_HIGH;
    pin.alternate = 2U;
    EX_CHECK(GPIO_Init(GPIOA, &pin));

    GPIO_StructInit(&pin);
    pin.pins = (1UL << 6U) | (1UL << 7U); /* PA6 = TIM3_CH1, PA7 = TIM3_CH2 */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_LOW;
    pin.pull = (uint32_t)GPIO_PULL_DOWN; /* defined low level when the wire is missing */
    pin.alternate = 1U;
    EX_CHECK(GPIO_Init(GPIOA, &pin));
}

static void GeneratorInit(uint32_t tim_hz)
{
    TIM_BaseInitTypeDef base;
    TIM_OCInitTypeDef oc;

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
    EX_CHECK(TIM_ChannelEnable(TIM1, 1U, 1U));
    EX_CHECK(TIM_GenerateUpdate(TIM1));
    /* TIM1 is an advanced timer: no output without MOE. No break / dead time is used here, so
     * this first BDTR write freezes LOCK at 0 (see TIM_ComplementaryPwm for the full order). */
    EX_CHECK(TIM_MainOutputEnable(TIM1, 1U));
    EX_CHECK(TIM_Enable(TIM1, 1U));
}

static void CaptureInit(void)
{
    TIM_BaseInitTypeDef base;
    TIM_ICInitTypeDef ic;
    TIM_SlaveTypeDef slave;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_TIM3));
    base.prescaler = 0U;
    base.period = 0xFFFFU;
    base.auto_reload_preload = 0U;
    EX_CHECK(TIM_BaseInit(TIM3, &base));

    ic.falling_edge = 0U; /* CH1: rising edge = period */
    ic.filter = 0U;
    ic.prescaler = 0U; /* every edge */
    EX_CHECK(TIM_InputCaptureInit(TIM3, 1U, &ic));
    ic.falling_edge = 1U; /* CH2: falling edge = high time */
    EX_CHECK(TIM_InputCaptureInit(TIM3, 2U, &ic));

    /* Reset mode on TI1FP1: each rising edge captures CCR1 and restarts the counter. */
    slave.mode = (uint32_t)TIM_SLAVE_RESET;
    slave.trigger = (uint32_t)TIM_TRIGGER_TI1FP1;
    slave.msm = 0U;
    EX_CHECK(TIM_SlaveConfig(TIM3, &slave));

    EX_CHECK(TIM_ChannelEnable(TIM3, 1U, 1U));
    EX_CHECK(TIM_ChannelEnable(TIM3, 2U, 1U));
    EX_CHECK(TIM_GenerateUpdate(TIM3));
    EX_CHECK(TIM_Enable(TIM3, 1U));
}

/* One period and the high time inside the same period. */
static void Measure(uint32_t *period, uint32_t *high)
{
    /* Flags of earlier edges (and overcaptures while the console printed) are stale. */
    EX_CHECK(TIM_ClearFlags(TIM3, TIM_FLAG_CC1 | TIM_FLAG_CC2 | TIM_FLAG_CC1_OVERCAPTURE |
                                      TIM_FLAG_CC2_OVERCAPTURE));
    EX_WAIT(TIM_GetCapture(TIM3, 1U, period), CAPTURE_TIMEOUT_MS); /* rising edge */
    /* A falling edge captured before this rising edge belongs to the previous period. */
    EX_CHECK(TIM_ClearFlags(TIM3, TIM_FLAG_CC2 | TIM_FLAG_CC2_OVERCAPTURE));
    EX_WAIT(TIM_GetCapture(TIM3, 2U, high), CAPTURE_TIMEOUT_MS); /* next falling edge */
}

int main(void)
{
    RCC_ClocksTypeDef clocks;
    uint32_t duty_set = 100U; /* permille */
    uint8_t all_ok = 1U;

    Ex_Init();
    Ex_Print("\r\nTIM_InputCapture: TIM1 PWM on PA8 measured by TIM3 on PA6 / PA7\r\n");
    EX_CHECK(RCC_GetClocks(0U, &clocks)); /* no HSE on the board */
    PinsInit();
    GeneratorInit(clocks.tim_pclk_hz);
    CaptureInit();

    for (;;)
    {
        uint32_t period = 0U;
        uint32_t high = 0U;
        uint32_t hz;
        uint32_t duty;
        uint8_t ok;

        EX_CHECK(TIM_SetCompare(TIM1, 1U, duty_set)); /* 1000 counts per period: CCR = permille */
        Ex_DelayMs(20U);                              /* let the new duty settle */
        Measure(&period, &high);

        if (period == 0U)
        {
            Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__); /* a period of 0 counts is impossible */
        }
        hz = clocks.tim_pclk_hz / period;
        duty = (high * 1000U) / period;
        /* Tolerance: 1 % of the frequency, 1 % absolute duty. */
        ok = ((hz >= ((PWM_HZ * 99U) / 100U)) && (hz <= ((PWM_HZ * 101U) / 100U)) &&
              (duty + 10U >= duty_set) && (duty <= duty_set + 10U))
                 ? 1U
                 : 0U;
        if (ok == 0U)
        {
            all_ok = 0U;
        }

        Ex_Print("set ");
        PrintPermille(duty_set);
        Ex_Print("  measured f = ");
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
