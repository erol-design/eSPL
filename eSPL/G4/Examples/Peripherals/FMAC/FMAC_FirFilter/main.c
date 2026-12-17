/* SPDX-License-Identifier: MIT */
/* FMAC_FirFilter: a 15-tap low-pass FIR filter in the filter math accelerator, fed and read by
 * the CPU (polling), compared sample by sample with a bit-exact software model, plus the cycles
 * per output against the same filter in software.
 *
 * Filter: Hamming-windowed sinc, cutoff 0.1 fs, DC gain 1 (coefficients sum to 32767), q1.15:
 *   |H| = -0.18 dB at 0.02 fs, -5.7 dB at 0.1 fs, -34 dB at 0.2 fs, -49 dB at 0.3 fs.
 * Input: 128 samples x[n] = 0.4 sin(2 pi 0.02 n) + 0.4 sin(2 pi 0.3 n) in q1.15 (peak < 0.8). The
 * output keeps the slow sine (amplitude ~0.39) and removes the fast one. sum(|b|) = 1.03, so
 * |y| <= 0.83: no output overflow at gain R = 0.
 *
 * FMAC arithmetic (RM0440 18.3.7, bit-exact model proven on silicon by G431_HwTest T21): each
 * q1.15 x q1.15 product (q2.30) is truncated to 22 fractional bits (>> 8) and summed in the 26-bit
 * q4.22 accumulator; the output is the accumulator truncated to q1.15 (>> 7, gain 2^R with R = 0).
 * Summing the full products first and shifting once (>> 15) differs by 1 LSB on some samples.
 * The FMAC produces the first output only when X1 holds p = 15 samples (no implicit zero history):
 * 128 inputs give 128 - 15 + 1 = 114 outputs, output i belongs to input index i + 14. (Preloading
 * X1 with FMAC_LoadX1 would provide a history instead.)
 *
 * Memory layout (16-bit words of the 256-word local memory): X2 coefficients 0..14, X1 input
 * buffer 15..29 (size p, FULL_WM 0 = threshold 1, rule X1 >= p + 2^FULL_WM - 1), Y output buffer
 * 30..45 (16 words, EMPTY_WM 0).
 *
 * Shows: the driver order ConfigBuffers -> ControlConfig(0) -> LoadX2 -> FilterStart ->
 * TryWrite / TryRead -> FilterStop; FMAC_Reset is self-clearing (GetState polled with a bound);
 * BUSY retried with a bound (EX_WAIT); WOULD_BLOCK on both sides handled in one loop (an unread Y
 * buffer stalls the filter, so the loop reads whenever data is there); error flags OVFL / UNFL /
 * SAT checked after the run (they clear only with FMAC_Reset). SYSCLK = 170 MHz for the timing.
 * A FAIL prints and stops (Ex_Fatal). */
#include <math.h>
#include "ex_board.h"

#define TAPS 15U
#define N_IN 128U
#define N_OUT (N_IN - TAPS + 1U) /* 114 */
#define PI_F 3.14159265358979f
#define RUN_TIMEOUT_MS 10U /* the run takes well below 1 ms at 170 MHz */

static const int16_t s_b[TAPS] = {-118, -133, 0,    696, 2205, 4257, 6075, 6803,
                                  6075, 4257, 2205, 696, 0,    -133, -118};
static int16_t s_x[N_IN];
static int16_t s_y[N_OUT];
static int16_t s_ref[N_OUT];

/* Bit-exact model of the FMAC FIR at R = 0 (right shifts of negative values are arithmetic on
 * Arm GCC and Arm Compiler 6). */
static void FirModel(void)
{
    uint32_t i;
    uint32_t k;

    for (i = 0U; i < N_OUT; i++)
    {
        uint32_t n = i + TAPS - 1U;
        int32_t acc = 0;

        for (k = 0U; k < TAPS; k++)
        {
            acc += ((int32_t)s_b[k] * (int32_t)s_x[n - k]) >> 8; /* q2.30 -> q4.22, truncated */
        }
        s_ref[i] = (int16_t)(acc >> 7); /* q4.22 -> q1.15, truncated */
    }
}

static void ResetUnit(void)
{
    uint32_t state = FMAC_STATE_RESET;
    uint32_t t0 = Ex_Millis();

    EX_CHECK(FMAC_Reset());
    EX_CHECK(FMAC_GetState(&state));
    while (state == FMAC_STATE_RESET) /* RESET clears itself within a few FMAC clocks */
    {
        if (Ex_Expired(t0, 2U) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
        EX_CHECK(FMAC_GetState(&state));
    }
}

static void StopOnError(SPL_Status status, uint32_t line)
{
    uint32_t flags = 0U;

    if ((status != SPL_OK) && (status != SPL_WOULD_BLOCK))
    {
        (void)FMAC_GetFlags(&flags); /* diagnosis only; the status itself stops the program */
        Ex_Print("FMAC flags ");
        Ex_PrintHex(flags);
        Ex_Print("\r\n");
        Ex_Fatal(status, line);
    }
}

/* Feeds all inputs and collects all outputs; returns the cycles from start to the last output. */
static uint32_t RunFilter(void)
{
    FMAC_LayoutTypeDef lay;
    uint32_t nin = 0U;
    uint32_t nout = 0U;
    uint32_t t0;
    uint32_t cyc;
    uint32_t ms0;

    lay.x2Base = 0U;
    lay.x2Size = (uint8_t)TAPS;
    lay.x1Base = (uint8_t)TAPS;
    lay.x1Size = (uint8_t)TAPS; /* p + 2^FULL_WM - 1 */
    lay.x1FullWm = 0U;
    lay.yBase = (uint8_t)(2U * TAPS);
    lay.ySize = 16U;
    lay.yEmptyWm = 0U;

    ResetUnit();
    EX_WAIT(FMAC_ConfigBuffers(&lay), 2U);
    EX_WAIT(FMAC_ControlConfig(0U), 2U); /* no interrupt, no DMA, no clipping */
    EX_WAIT(FMAC_LoadX2(s_b, (uint8_t)TAPS, (const int16_t *)0, 0U), 2U);

    t0 = DWT->CYCCNT;
    ms0 = Ex_Millis();
    EX_WAIT(FMAC_FilterStart(FMAC_FUNC_FIR, (uint8_t)TAPS, 0U, 0U), 2U);
    while (nout < N_OUT)
    {
        SPL_Status st;

        if (nin < N_IN)
        {
            st = FMAC_TryWrite(s_x[nin]); /* WOULD_BLOCK: X1 full, read outputs first */
            StopOnError(st, (uint32_t)__LINE__);
            nin += (st == SPL_OK) ? 1U : 0U;
        }
        st = FMAC_TryRead(&s_y[nout]); /* WOULD_BLOCK: no output yet */
        StopOnError(st, (uint32_t)__LINE__);
        nout += (st == SPL_OK) ? 1U : 0U;
        if (Ex_Expired(ms0, RUN_TIMEOUT_MS) != 0U)
        {
            Ex_Print("FMAC run timeout: inputs ");
            Ex_PrintU32(nin);
            Ex_Print(", outputs ");
            Ex_PrintU32(nout);
            Ex_Print("\r\n");
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
    }
    cyc = DWT->CYCCNT - t0;
    EX_CHECK(FMAC_FilterStop());
    return cyc;
}

static int32_t Peak(const int16_t *v, uint32_t n)
{
    int32_t peak = 0;
    uint32_t i;

    for (i = 0U; i < n; i++)
    {
        int32_t a = (v[i] < 0) ? -(int32_t)v[i] : (int32_t)v[i];

        peak = (a > peak) ? a : peak;
    }
    return peak;
}

int main(void)
{
    uint32_t cyc_fmac;
    uint32_t cyc_sw;
    uint32_t t0;
    uint32_t flags = 0U;
    uint32_t mismatches = 0U;
    uint32_t i;

    Ex_Init();
    Ex_SystemClock170MHz();
    Ex_Print("\r\nFMAC_FirFilter: 15-tap low-pass FIR, FMAC vs software model\r\n");

    for (i = 0U; i < N_IN; i++)
    {
        float v = (0.4f * sinf(2.0f * PI_F * 0.02f * (float)i)) +
                  (0.4f * sinf(2.0f * PI_F * 0.3f * (float)i));

        s_x[i] = (int16_t)lrintf(v * 32768.0f);
    }

    /* DWT cycle counter: Cortex-M4 core register, no eSPL driver (direct access). */
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_FMAC)); /* caller duty: AHB clock first */
    cyc_fmac = RunFilter();
    EX_CHECK(FMAC_GetFlags(&flags));

    t0 = DWT->CYCCNT;
    FirModel();
    cyc_sw = DWT->CYCCNT - t0;

    for (i = 0U; i < N_OUT; i++)
    {
        mismatches += (s_y[i] != s_ref[i]) ? 1U : 0U;
    }
    Ex_Print("outputs ");
    Ex_PrintU32(N_OUT);
    Ex_Print(", first:");
    for (i = 0U; i < 6U; i++)
    {
        Ex_Print(" ");
        Ex_PrintI32(s_y[i]);
    }
    Ex_Print("\r\ninput peak ");
    Ex_PrintI32(Peak(s_x, N_IN));
    Ex_Print(", output peak ");
    Ex_PrintI32(Peak(s_y, N_OUT));
    Ex_Print(" (0.3 fs removed, 0.02 fs kept)\r\n");
    Ex_Print("per output: FMAC ");
    Ex_PrintU32(cyc_fmac / N_OUT);
    Ex_Print(" cycles (polled through the driver), software model ");
    Ex_PrintU32(cyc_sw / N_OUT);
    Ex_Print(" cycles\r\n");
    Ex_Print("FMAC_SR ");
    Ex_PrintHex(flags);
    Ex_Print(", mismatches vs model ");
    Ex_PrintU32(mismatches);
    if ((mismatches != 0U) || ((flags & FMAC_ERRORS_ALL) != 0U))
    {
        Ex_Print("  FAIL\r\n");
        Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__);
    }
    Ex_Print("  PASS\r\n");

    for (;;)
    {
        Ex_LedToggle(); /* slow blink: the check passed (a FAIL stops in Ex_Fatal) */
        Ex_DelayMs(1000U);
    }
}
