/* SPDX-License-Identifier: MIT */
/* HRTIM_DeadTime: HRTIM1 timer A drives one half bridge with complementary outputs and dead
 * time: output 1 on PA8 (HRTIM1_CHA1, high side) and output 2 on PA9 (HRTIM1_CHA2, low side),
 * 100 kHz, 30 % duty, 100 ns dead time on both edges. B1 switches both outputs to IDLE (both
 * low, the safe level) and back to RUN.
 * NUCLEO-G474RE only (HRTIM1 exists on G474 / G484 / G414); on a SKU without HRTIM1 the example
 * prints that it needs another SKU and stops.
 *   SYSCLK 170 MHz (Ex_SystemClock170MHz), APB2 /1: fHRTIM = 170 MHz, tHRTIM = 5.88 ns.
 *   CKPSC 0: fHRCK = 32 x fHRTIM = 5.44 GHz; PER = 54400 -> 100 kHz; CMP1 = 16320 -> 30 %.
 *   Dead time: tDTG = 2^DTPRSC x tHRTIM / 8 (RM0440 28.5.26); DTPRSC 3 -> tDTG = tHRTIM =
 *   5.88 ns, 100 ns -> 17 steps (rounded up), range 1..511 steps (3.0 us).
 *   Output 1 reference: set on the period event, reset on CMP1. With DTEN = 1 output 2 is the
 *   complement of that reference; SETA2R / RSTA2R are not significant (RM0440 28.3.4,
 *   Deadtime), so the output 2 configuration only sets polarity, idle and fault levels.
 *   Output 1 high = CMP1 - rising dead time = 3.0 us - 0.1 us; output 2 high = 7.0 us - 0.1 us.
 * Shows:
 *   - HRTIM_DeadTimeConfig with the timer stopped and both outputs disabled (driver STATE check);
 *     rising or falling dead time 0 is refused (both switches would conduct at the same edge).
 *   - RM0440 28.3.24 start order with dead time: outputs enabled (RUN, both inactive), then the
 *     output state forced by software (HRTIM_ForceOutput: output 1 inactive -> output 2 active
 *     after the falling dead time: low side on, the usual bootstrap start), then the counter.
 *     The first output 1 pulse starts at the first period event.
 *   - Idle level 0 on both outputs (IDLES = 0, POL = 0: inactive = low) is the safe state that
 *     HRTIM_OutputDisable selects; the RUN restart repeats enable + force.
 *   - DLL calibration before the counter start (HRTIM_CounterEnable refuses DLLRDY = 0).
 * Note: the dead time on silicon (shape, exact edges) is still open in the driver contract
 * (Docs/v0.14_HRTIM_CONTRACT.md, "Not yet on hardware"); check it with a scope. */
#include "ex_board.h"

#if defined(HRTIM1)

#define PWM_HZ 100000UL
#define DUTY_PERMILLE 300U
#define DEAD_TIME_NS 100U
#define HRTIM_CKPSC 0U     /* fHRCK = 32 x fHRTIM */
#define HRTIM_DTPRSC 3U    /* tDTG = tHRTIM */
#define HRTIM_DT_MAX 511U  /* DTRx / DTFx field maximum */
#define HRTIM_AF 13U       /* PA8 = HRTIM1_CHA1, PA9 = HRTIM1_CHA2 (DS12288 AF table) */
#define DLL_TIMEOUT_MS 10U /* DLLRDY came within 1 ms at 170 MHz (T15) */
#define DLL_RATE 3U        /* CALRTE 11: every 2048 x tHRTIM = 12 us (RM0440 28.5.75) */
#define OUTPUTS (HRTIM_OUTPUT_BIT(HRTIM_TIMER_A, 1U) | HRTIM_OUTPUT_BIT(HRTIM_TIMER_A, 2U))

static void PinsInit(void)
{
    GPIO_InitTypeDef pin;

    EX_CHECK(RCC_GpioClockEnable(GPIOA));
    GPIO_StructInit(&pin);
    pin.pins = (1UL << 8U) | (1UL << 9U); /* PA8 = CHA1, PA9 = CHA2 */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_VERY_HIGH;
    pin.pull = (uint32_t)GPIO_PULL_DOWN; /* gate drivers off before the HRTIM drives */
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

/* RUN: outputs enabled, complementary start state forced (RM0440 28.3.24). */
static void OutputsRun(void)
{
    EX_CHECK(HRTIM_OutputEnable(OUTPUTS));
    EX_CHECK(HRTIM_ForceOutput(HRTIM_TIMER_A, 1U, 0U)); /* reference inactive: low side on */
}

static void HalfBridgeInit(uint32_t fhrtim_hz)
{
    HRTIM_TimerInitTypeDef tim;
    HRTIM_OutputTypeDef out;
    HRTIM_DeadTimeTypeDef dt;
    uint32_t per;
    uint32_t dt_steps;

    /* PER = 32 x fHRTIM / fPWM (64-bit: 5.44 GHz overflows 32 bits). */
    per = (uint32_t)(((uint64_t)fhrtim_hz * 32U + (PWM_HZ / 2U)) / PWM_HZ);
    /* Dead-time steps at tDTG = tHRTIM (DTPRSC 3), rounded up: never shorter than asked. */
    dt_steps = (uint32_t)(((uint64_t)DEAD_TIME_NS * fhrtim_hz + 999999999ULL) / 1000000000ULL);
    if ((dt_steps == 0U) || (dt_steps > HRTIM_DT_MAX))
    {
        Ex_Fatal(SPL_ERR_PARAM, (uint32_t)__LINE__); /* dead time not representable */
    }

    tim.prescaler = HRTIM_CKPSC;
    tim.period = per;
    tim.repetition = 0U;
    tim.continuous = 1U;
    tim.retrigger = 0U;
    tim.preload = 0U; /* fixed duty: PER / CMP1 written once, active at once */
    tim.update_on_rep = 0U;
    EX_CHECK(HRTIM_TimerInit(HRTIM_TIMER_A, &tim));
    EX_CHECK(HRTIM_SetCompare(HRTIM_TIMER_A, 1U, (per * DUTY_PERMILLE) / 1000U));

    out.set_sources = HRTIM_SRC_PER; /* reference waveform (output 1) */
    out.reset_sources = HRTIM_SRC_CMP1;
    out.polarity = 0U;    /* active high */
    out.idle_level = 0U;  /* IDLE = inactive = low: both switches off */
    out.fault_state = 0U; /* no fault input configured */
    EX_CHECK(HRTIM_OutputConfig(HRTIM_TIMER_A, 1U, &out));
    out.set_sources = 0U; /* not significant with DTEN = 1 */
    out.reset_sources = 0U;
    EX_CHECK(HRTIM_OutputConfig(HRTIM_TIMER_A, 2U, &out));

    dt.enable = 1U;
    dt.prescaler = HRTIM_DTPRSC;
    dt.rising = dt_steps;  /* delay of output 1 rising after output 2 falls */
    dt.falling = dt_steps; /* delay of output 2 rising after output 1 falls */
    EX_CHECK(HRTIM_DeadTimeConfig(HRTIM_TIMER_A, &dt));

    PinsInit(); /* from here on the HRTIM controls PA8 / PA9 (IDLE level) */
    OutputsRun();
    EX_CHECK(HRTIM_CounterEnable(HRTIM_TIMER_BIT(HRTIM_TIMER_A), 1U));

    Ex_Print("PER ");
    Ex_PrintU32(per);
    Ex_Print(", CMP1 ");
    Ex_PrintU32((per * DUTY_PERMILLE) / 1000U);
    Ex_Print(", dead time ");
    Ex_PrintU32(dt_steps);
    Ex_Print(" x tHRTIM (DTPRSC ");
    Ex_PrintU32(HRTIM_DTPRSC);
    Ex_Print(")\r\n");
}

static void PrintOutputs(void)
{
    uint32_t enabled = 0U;
    uint32_t disable_status = 0U;

    EX_CHECK(HRTIM_OutputStatus(&enabled, &disable_status));
    Ex_Print((enabled == OUTPUTS) ? "outputs RUN" : "outputs IDLE (both low)");
    Ex_Print(", OENR ");
    Ex_PrintHex(enabled);
    Ex_Print("\r\n");
}

int main(void)
{
    RCC_ClocksTypeDef clocks;
    uint8_t running = 1U;
    uint8_t was_pressed = 0U;

    Ex_Init();
    Ex_SystemClock170MHz();
    Ex_Print("\r\nHRTIM_DeadTime: timer A CHA1 PA8 / CHA2 PA9, 100 kHz, 30 %, dead time "
             "100 ns; B1 = RUN / IDLE\r\n");
    EX_CHECK(RCC_GetClocks(EX_HSE_HZ, &clocks));
    /* fHRTIM is the APB2 clock (RM0440 28.3.3): it equals the timer clock only with APB2 /1. */
    if (clocks.pclk2_hz != clocks.tim_apb2_hz)
    {
        Ex_Fatal(SPL_ERR_STATE, (uint32_t)__LINE__);
    }
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_HRTIM1));
    EX_CHECK(RCC_AssertPeriphReset(RCC_PERIPH_HRTIM1)); /* outputs, DTxR locks, DLL: reset */
    EX_CHECK(RCC_ReleasePeriphReset(RCC_PERIPH_HRTIM1));
    DllCalibrate();
    HalfBridgeInit(clocks.pclk2_hz);
    PrintOutputs();

    for (;;)
    {
        uint8_t pressed = Ex_ButtonPressed();

        if ((pressed != 0U) && (was_pressed == 0U))
        {
            if (running != 0U)
            {
                EX_CHECK(HRTIM_OutputDisable(OUTPUTS)); /* IDLE: both inactive at once */
                running = 0U;
            }
            else
            {
                OutputsRun();
                running = 1U;
            }
            PrintOutputs();
        }
        was_pressed = pressed;
        Ex_Led(running);
        Ex_DelayMs(20U); /* sampling period = debounce time of B1 */
    }
}

#else /* no HRTIM1 on this SKU */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nHRTIM_DeadTime: needs a SKU with HRTIM1 (NUCLEO-G474RE)\r\n");
    for (;;)
    {
    }
}

#endif
