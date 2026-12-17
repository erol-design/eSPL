/* SPDX-License-Identifier: MIT */
/* HRTIM_Pwm: HRTIM1 timer A output 1 (PA8, HRTIM1_CHA1, AF13) produces a 100 kHz PWM with the
 * high-resolution clock; the duty steps 10 % -> 90 % in 10 % steps, one step per second.
 * NUCLEO-G474RE only (HRTIM1 exists on G474 / G484 / G414); on a SKU without HRTIM1 the example
 * prints that it needs another SKU and stops.
 *   SYSCLK 170 MHz (Ex_SystemClock170MHz), APB2 /1: fHRTIM = 170 MHz, inside the DLL range
 *   (DS12288 Table 59: fHRTIM up to 170 MHz for the DLL calibration).
 *   CKPSC 0: fHRCK = 32 x 170 MHz = 5.44 GHz, one step tHRCK = 184 ps.
 *   PER = 5.44 GHz / 100 kHz = 54400 (RM0440 Table 232 limits at CKPSC 0: 0x0060..0xFFDF; the
 *   period is PER x tHRCK, measured on G474RE in T15). CMP1 = PER x duty, e.g. 5440 for 10 %.
 *   Output 1: set on the period event, reset on CMP1 -> high for CMP1 x tHRCK.
 * Shows:
 *   - The DLL first: HRTIM_DllCalibrationStart, bounded poll of HRTIM_DllReady, then periodic
 *     calibration (HRTIM_DllPeriodic); HRTIM_CounterEnable refuses to start while DLLRDY = 0
 *     (RM0440 28.3.24).
 *   - Timer init with the prescaler first (it cannot change once the timer runs), then compare
 *     and output crossbar, then the pin AF, output enable, counter enable (header usage line).
 *   - Preload (PREEN = 1) with an update on every repetition event (TxREPU, REP = 0: every
 *     period): a new CMP1 written while running takes effect at the next period boundary, never
 *     inside a period. HRTIM_SoftwareUpdate transfers the first PER / CMP1 before the start.
 *   - HRTIM_GetFlags / HRTIM_ClearFlags: the CMP1, REP and UPD flags prove the counter runs.
 *   - HRTIM1 is reset through RCC first: a debugger reload without reset would find the outputs
 *     and the DLL in their old state.
 * Note: HRTIM_OutputStatus reports the output in RUN (OENR); ODSR is not significant while the
 * output is enabled (RM0440 28.5.63). */
#include "ex_board.h"

#if defined(HRTIM1)

#define PWM_HZ 100000UL
#define HRTIM_CKPSC 0U     /* fHRCK = 32 x fHRTIM */
#define HRTIM_AF 13U       /* PA8 = HRTIM1_CHA1 (verified on NUCLEO-G474RE, T15) */
#define DLL_TIMEOUT_MS 10U /* DLLRDY came within 1 ms at 170 MHz (T15) */
/* CALRTE 11: periodic calibration every 2048 x tHRTIM = 12 us at 170 MHz (RM0440 28.5.75), the
 * most frequent rate; the one run on NUCLEO-G474RE in T15. */
#define DLL_RATE 3U
#define STEP_MS 1000U

static void PinInit(void)
{
    GPIO_InitTypeDef pin;

    EX_CHECK(RCC_GpioClockEnable(GPIOA));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << 8U; /* PA8 = HRTIM1_CHA1 */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_VERY_HIGH; /* 100 kHz edges with ns placement */
    pin.pull = (uint32_t)GPIO_PULL_DOWN;        /* defined low level before the HRTIM drives */
    pin.alternate = HRTIM_AF;
    EX_CHECK(GPIO_Init(GPIOA, &pin));
}

static void DllCalibrate(void)
{
    uint8_t ready = 0U;

    EX_CHECK(HRTIM_DllCalibrationStart());
    EX_WAIT_FLAG(HRTIM_DllReady(&ready), ready, DLL_TIMEOUT_MS);
    EX_CHECK(HRTIM_DllPeriodic(1U, DLL_RATE));
}

static uint32_t HrtimInit(uint32_t fhrtim_hz)
{
    HRTIM_TimerInitTypeDef tim;
    HRTIM_OutputTypeDef out;
    uint32_t per;

    /* PER = fHRCK / fPWM, fHRCK = 32 x fHRTIM (CKPSC 0) = 5.44 GHz: 64-bit arithmetic (it
     * overflows 32 bits), rounded to the nearest step. */
    per = (uint32_t)(((uint64_t)fhrtim_hz * 32U + (PWM_HZ / 2U)) / PWM_HZ);

    tim.prescaler = HRTIM_CKPSC;
    tim.period = per;
    tim.repetition = 0U; /* repetition event every period */
    tim.continuous = 1U;
    tim.retrigger = 0U;
    tim.preload = 1U;       /* PER / CMP through the preload registers */
    tim.update_on_rep = 1U; /* preload transfer on every repetition event */
    EX_CHECK(HRTIM_TimerInit(HRTIM_TIMER_A, &tim));
    EX_CHECK(HRTIM_SetCompare(HRTIM_TIMER_A, 1U, per / 10U)); /* 10 % */
    /* With PREEN = 1 the writes above are in the preload registers: transfer them now. */
    EX_CHECK(HRTIM_SoftwareUpdate(HRTIM_TIMER_BIT(HRTIM_TIMER_A)));

    out.set_sources = HRTIM_SRC_PER;
    out.reset_sources = HRTIM_SRC_CMP1;
    out.polarity = 0U;    /* active high */
    out.idle_level = 0U;  /* inactive (low) in IDLE: the safe level */
    out.fault_state = 0U; /* no fault input configured */
    EX_CHECK(HRTIM_OutputConfig(HRTIM_TIMER_A, 1U, &out));
    PinInit(); /* from here on the HRTIM controls PA8 (IDLE level) */
    EX_CHECK(HRTIM_OutputEnable(HRTIM_OUTPUT_BIT(HRTIM_TIMER_A, 1U)));
    EX_CHECK(HRTIM_CounterEnable(HRTIM_TIMER_BIT(HRTIM_TIMER_A), 1U));
    return per;
}

int main(void)
{
    RCC_ClocksTypeDef clocks;
    uint32_t per;
    uint32_t flags = 0U;
    uint32_t enabled = 0U;
    uint32_t disable_status = 0U;
    uint32_t duty_pct = 10U;
    uint32_t last_step;

    Ex_Init();
    Ex_SystemClock170MHz();
    Ex_Print("\r\nHRTIM_Pwm: HRTIM1 timer A output 1 on PA8, 100 kHz, 184 ps steps\r\n");
    EX_CHECK(RCC_GetClocks(EX_HSE_HZ, &clocks));
    /* fHRTIM is the APB2 clock (RM0440 28.3.3): it equals the timer clock only with APB2 /1. */
    if (clocks.pclk2_hz != clocks.tim_apb2_hz)
    {
        Ex_Fatal(SPL_ERR_STATE, (uint32_t)__LINE__);
    }
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_HRTIM1));
    EX_CHECK(RCC_AssertPeriphReset(RCC_PERIPH_HRTIM1));
    EX_CHECK(RCC_ReleasePeriphReset(RCC_PERIPH_HRTIM1));
    DllCalibrate();
    per = HrtimInit(clocks.pclk2_hz);

    EX_CHECK(HRTIM_OutputStatus(&enabled, &disable_status));
    Ex_DelayMs(1U); /* about 100 periods */
    EX_CHECK(HRTIM_GetFlags(HRTIM_TIMER_A, &flags));
    Ex_Print("fHRTIM ");
    Ex_PrintU32(clocks.pclk2_hz);
    Ex_Print(" Hz, PER ");
    Ex_PrintU32(per);
    Ex_Print(", OENR ");
    Ex_PrintHex(enabled);
    Ex_Print(", flags CMP1 ");
    Ex_PrintU32(((flags & HRTIM_TIMFLAG_CMP1) != 0U) ? 1U : 0U);
    Ex_Print(" REP ");
    Ex_PrintU32(((flags & HRTIM_TIMFLAG_REP) != 0U) ? 1U : 0U);
    Ex_Print(" UPD ");
    Ex_PrintU32(((flags & HRTIM_TIMFLAG_UPD) != 0U) ? 1U : 0U);
    Ex_Print("\r\n");
    EX_CHECK(HRTIM_ClearFlags(HRTIM_TIMER_A,
                              HRTIM_TIMFLAG_CMP1 | HRTIM_TIMFLAG_REP | HRTIM_TIMFLAG_UPD));

    last_step = Ex_Millis();
    for (;;)
    {
        if (Ex_Expired(last_step, STEP_MS) != 0U)
        {
            uint32_t cmp;

            last_step += STEP_MS;
            duty_pct = (duty_pct >= 90U) ? 10U : (duty_pct + 10U);
            cmp = (per * duty_pct) / 100U;
            /* Preloaded: active at the next period boundary. */
            EX_CHECK(HRTIM_SetCompare(HRTIM_TIMER_A, 1U, cmp));
            Ex_Print("duty ");
            Ex_PrintU32(duty_pct);
            Ex_Print(" %, CMP1 ");
            Ex_PrintU32(cmp);
            Ex_Print(" (high ");
            /* high time in ns = CMP1 x 1e9 / fHRCK, fHRCK = 32 x fHRTIM */
            Ex_PrintU32(
                (uint32_t)(((uint64_t)cmp * 1000000000ULL) / ((uint64_t)clocks.pclk2_hz * 32U)));
            Ex_Print(" ns)\r\n");
            Ex_LedToggle();
        }
    }
}

#else /* no HRTIM1 on this SKU */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nHRTIM_Pwm: needs a SKU with HRTIM1 (NUCLEO-G474RE)\r\n");
    for (;;)
    {
    }
}

#endif
