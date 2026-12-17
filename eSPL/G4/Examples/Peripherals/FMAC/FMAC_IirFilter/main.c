/* SPDX-License-Identifier: MIT */
/* FMAC_IirFilter: a first-order IIR low-pass filter (direct form 1) in the filter math
 * accelerator, then the same coefficients with a wrong gain to show instability and output
 * clipping.
 *
 * Filter (FMAC convention, RM0440 18.3.9: y[n] = 2^R * (b0 x[n] + b1 x[n-1] + a1 y[n-1]), the
 * feedback coefficients are ADDED, i.e. they are the negated denominator coefficients of the usual
 * H(z) = (b0 + b1 z^-1) / (1 - a1 z^-1) notation):
 *   b0 = b1 = 0.0625 (2048), a1 = 0.875 (28672), R = 0. Pole at z = 0.875, zero at z = -1,
 *   DC gain (b0 + b1) / (1 - a1) = 1, time constant ~ 1 / (1 - a1) = 8 samples.
 *   FMAC parameters: P = 2 feed-forward taps, Q = 1 feedback tap (Q < P, P 2..64).
 * Input: 96 samples: 8 zeros, 56 samples of +0.75 (24576), 32 samples of -0.5 (-16384).
 *
 * Run A (R = 0): X1 is preloaded with P - 1 = 1 zero (input history x[-1]) and Y with Q = 1 zero
 * (feedback history y[-1]), so the first input produces the first output and the history is
 * defined (RM0440 18.3.9: without a Y preload the feedback starts from undefined memory). The
 * outputs are compared with a software model of the FMAC arithmetic (RM0440 18.3.7, products
 * truncated to q4.22, sum truncated to q1.15; bit exact for the FIR in G431_HwTest T21). Each
 * model step uses the previous FMAC output as y[n-1] (the value the FMAC feeds back from its Y
 * buffer), so a difference cannot build up through the feedback loop (with its own feedback a
 * 1 LSB step difference could grow towards 1 / (1 - a1) = 8 LSB). PASS: every output within
 * 1 LSB of the model step (the bit-exact count is printed; summing the full products first and
 * truncating once differs from the per-product truncation by less than 1 LSB).
 *
 * Run B: the same coefficients with R = 1 and CLIPEN = 1. The gain 2^R multiplies the feedback
 * too: the loop gain becomes 2 * 0.875 = 1.75 > 1, the pole leaves the unit circle and the output
 * runs away. Designs with |a| > 1 must divide ALL coefficients by 2^R before loading them. With
 * CLIPEN = 1 the output saturates at 0x7FFF and stays there (the clipped value is fed back);
 * with CLIPEN = 0 it would wrap around and oscillate. PASS: the last 16 outputs are 0x7FFF.
 * Note: FMAC_SR.SAT reports only a wrap of the 26-bit accumulator (partial sums beyond -8..+8,
 * RM0440 18.3.7 / 18.4.6), not an output beyond q1.15; here the accumulator stays below 1, so
 * SAT is expected to stay 0 although every output is clipped (printed as information).
 * Stability notes: pole radius |2^R * a| < 1 for a first-order section; in direct form 1 a large
 * input step with coefficients near 1 gives large partial sums (RM0440 18.3.9 note 3), keep the
 * accumulator below 8.
 *
 * Memory layout (16-bit words): X2 = b0 b1 a1 at 0..2, X1 at 3..6 (size P + 2, FULL_WM 0),
 * Y at 7..10 (size Q + 3, EMPTY_WM 0); IIR needs X1 and Y disjoint.
 * Shows: FMAC_Reset + full reload before each run (driver contract open items 4 and 5);
 * LoadX2 with b and a, LoadX1 / LoadY preloads, ControlConfig(CLIPEN), FilterStart with P, Q, R;
 * bounded BUSY / WOULD_BLOCK handling. A FAIL prints and stops (Ex_Fatal). Clock: HSI16 16 MHz
 * (no timing in this example). */
#include "ex_board.h"

#define P_TAPS 2U
#define Q_TAPS 1U
#define N_IN 96U
#define RUN_TIMEOUT_MS 20U
#define TOLERANCE_LSB 1

static const int16_t s_b[P_TAPS] = {2048, 2048}; /* 0.0625, 0.0625 */
static const int16_t s_a[Q_TAPS] = {28672};      /* 0.875 (added feedback) */
static const int16_t s_zero[1] = {0};
static int16_t s_x[N_IN];
static int16_t s_y[N_IN];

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

/* Reset, reload and run the filter over s_x; outputs in s_y; returns FMAC_SR after the run. */
static uint32_t RunFilter(uint8_t r, uint32_t control)
{
    FMAC_LayoutTypeDef lay;
    uint32_t nin = 0U;
    uint32_t nout = 0U;
    uint32_t flags = 0U;
    uint32_t ms0;

    lay.x2Base = 0U;
    lay.x2Size = (uint8_t)(P_TAPS + Q_TAPS);
    lay.x1Base = (uint8_t)(P_TAPS + Q_TAPS);
    lay.x1Size = (uint8_t)(P_TAPS + 2U); /* >= P + 2^FULL_WM - 1 */
    lay.x1FullWm = 0U;
    lay.yBase = (uint8_t)(lay.x1Base + lay.x1Size);
    lay.ySize = (uint8_t)(Q_TAPS + 3U); /* >= Q + 2^EMPTY_WM */
    lay.yEmptyWm = 0U;

    ResetUnit(); /* clears OVFL / UNFL / SAT, pointers and PARAM; reload everything */
    EX_WAIT(FMAC_ConfigBuffers(&lay), 2U);
    EX_WAIT(FMAC_ControlConfig(control), 2U); /* CLIPEN does not block the loads */
    EX_WAIT(FMAC_LoadX2(s_b, (uint8_t)P_TAPS, s_a, (uint8_t)Q_TAPS), 2U);
    EX_WAIT(FMAC_LoadX1(s_zero, (uint8_t)(P_TAPS - 1U)), 2U); /* x[-1] = 0 */
    EX_WAIT(FMAC_LoadY(s_zero, (uint8_t)Q_TAPS), 2U);         /* y[-1] = 0 */
    EX_WAIT(FMAC_FilterStart(FMAC_FUNC_IIR, (uint8_t)P_TAPS, (uint8_t)Q_TAPS, r), 2U);

    ms0 = Ex_Millis();
    while (nout < N_IN)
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
    EX_CHECK(FMAC_FilterStop());
    EX_CHECK(FMAC_GetFlags(&flags));
    return flags;
}

/* Software model of run A (R = 0, no clipping needed: |y| <= 0.75). Arithmetic right shifts of
 * negative values on Arm GCC and Arm Compiler 6. */
static int16_t ModelStep(int16_t x, int16_t x1, int16_t y1)
{
    int32_t acc = ((int32_t)s_b[0] * (int32_t)x) >> 8; /* q2.30 -> q4.22, truncated */

    acc += ((int32_t)s_b[1] * (int32_t)x1) >> 8;
    acc += ((int32_t)s_a[0] * (int32_t)y1) >> 8;
    return (int16_t)(acc >> 7); /* q4.22 -> q1.15, truncated */
}

static void Fail(uint32_t line)
{
    Ex_Print("  FAIL\r\n");
    Ex_Fatal(SPL_ERR_HW, line);
}

static void RunA(void)
{
    int16_t x1 = 0;
    int16_t y1 = 0;
    int32_t max_diff = 0;
    uint32_t exact = 0U;
    uint32_t flags;
    uint32_t i;

    flags = RunFilter(0U, 0U);
    Ex_Print("run A (R = 0): n, x, FMAC y, model y\r\n");
    for (i = 0U; i < N_IN; i++)
    {
        int16_t ref = ModelStep(s_x[i], x1, y1);
        int32_t d = (int32_t)s_y[i] - (int32_t)ref;

        d = (d < 0) ? -d : d;
        max_diff = (d > max_diff) ? d : max_diff;
        exact += (d == 0) ? 1U : 0U;
        x1 = s_x[i];
        y1 = s_y[i]; /* feed back the FMAC output, like its Y buffer: errors do not accumulate */
        if ((i % 8U) == 7U)
        {
            Ex_Print("  ");
            Ex_PrintU32(i);
            Ex_Print(", ");
            Ex_PrintI32(s_x[i]);
            Ex_Print(", ");
            Ex_PrintI32(s_y[i]);
            Ex_Print(", ");
            Ex_PrintI32(ref);
            Ex_Print("\r\n");
        }
    }
    Ex_Print("run A: FMAC_SR ");
    Ex_PrintHex(flags);
    Ex_Print(", bit-exact ");
    Ex_PrintU32(exact);
    Ex_Print(" of ");
    Ex_PrintU32(N_IN);
    Ex_Print(", max difference ");
    Ex_PrintI32(max_diff);
    Ex_Print(" LSB (limit 1)");
    if ((max_diff > TOLERANCE_LSB) || ((flags & FMAC_ERRORS_ALL) != 0U))
    {
        Fail((uint32_t)__LINE__);
    }
    Ex_Print("  PASS\r\n");
}

static void RunB(void)
{
    uint32_t flags;
    uint32_t i;
    uint8_t stuck = 1U;

    flags = RunFilter(1U, FMAC_CR_CLIPEN); /* gain 2 also on the feedback: unstable */
    Ex_Print("run B (R = 1, CLIPEN = 1): y[8..15]");
    for (i = 8U; i < 16U; i++)
    {
        Ex_Print(" ");
        Ex_PrintI32(s_y[i]);
    }
    for (i = N_IN - 16U; i < N_IN; i++)
    {
        stuck = (s_y[i] == 32767) ? stuck : 0U;
    }
    Ex_Print("\r\nrun B: FMAC_SR ");
    Ex_PrintHex(flags);
    Ex_Print(" (SAT = accumulator wrap only), last 16 outputs clipped at 32767: ");
    Ex_Print((stuck != 0U) ? "yes" : "no");
    if (stuck == 0U)
    {
        Fail((uint32_t)__LINE__);
    }
    Ex_Print("  PASS\r\n");
}

int main(void)
{
    uint32_t i;

    Ex_Init();
    Ex_Print("\r\nFMAC_IirFilter: first-order IIR low-pass, then an unstable gain\r\n");

    for (i = 0U; i < N_IN; i++)
    {
        s_x[i] = (i < 8U) ? (int16_t)0 : ((i < 64U) ? (int16_t)24576 : (int16_t)-16384);
    }
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_FMAC)); /* caller duty: AHB clock first */

    RunA();
    RunB();
    Ex_Print("all PASS\r\n");

    for (;;)
    {
        Ex_LedToggle(); /* slow blink: every check passed (a FAIL stops in Ex_Fatal) */
        Ex_DelayMs(1000U);
    }
}
