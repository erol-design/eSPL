/* SPDX-License-Identifier: MIT */
/* CORDIC_SinCos: cosine and sine of 256 angles over the full circle with the CORDIC coprocessor,
 * compared with the single-precision libm (cosf / sinf); then the same sweep in the packed q1.15
 * format; then the time per cosine + sine pair, CORDIC through the driver against cosf + sinf.
 *
 * Numbers (SYSCLK = HCLK = 170 MHz, Ex_SystemClock170MHz):
 *   q1.31 run: FUNC = COSINE, ARG1 = angle / pi in q1.31 (0x80000000 = -pi, 0x40000000 = pi/2),
 *     ARG2 = modulus 0x7FFFFFFF (~1.0), two writes; RES1 = m * cos, RES2 = m * sin, two reads.
 *     Angles k * 2^24 - 2^31, k = 0..255 (step 2 pi / 256 = 1.41 deg).
 *   PRECISION 6 (24 iterations, 6 CORDIC clocks): RM0440 Table 118 residual error 2^-19 plus up
 *     to 2^-20 rounding = 6144 q1.31 LSB. The float reference itself carries up to about 600 LSB
 *     (float angle product 2^-24 * pi, cosf / sinf 1 ulp, conversion of the result), so the PASS
 *     limit is 6144 + 1024 = 7168 LSB (3.3e-6). PRECISION above 6 is not better (driver contract:
 *     PRECISION 15 measured worse on silicon).
 *   q1.15 run: ARGSIZE = RESSIZE = 16 bit, one write (ARG1 angle in bits 15:0, ARG2 modulus 0x7FFF
 *     in bits 31:16, CORDIC_PackQ15), one read (cos in 15:0, sin in 31:16, CORDIC_UnpackQ15).
 *     Table 118 q1.15: 2^-16 plus up to 2^-16 rounding = 2^-15 = 65536 q1.31 LSB; limit 66560
 *     with the float margin. Half the bus transfers of the q1.31 run.
 * Errors are printed in q1.31 LSB (2^-31) for both runs.
 *
 * Shows: CORDIC AHB clock before any call; one caller-owned CORDIC_ContextTypeDef for all calls;
 * CORDIC_Config with the result path empty (outstanding = 0, RRDY = 0) and both 32-bit arguments
 * written after a function change (ARG2 is not specified after a FUNC change, contract O4);
 * scaling done by the caller (angle / pi in, multiply by pi when needed); CORDIC_TryRead polled
 * with a bound (EX_WAIT) instead of a stalling RDATA read. A FAIL prints and stops (Ex_Fatal). */
#include <math.h>
#include "ex_board.h"

#define ANGLES 256U
#define PI_F 3.14159265358979f
#define Q31_F 2147483648.0f     /* 2^31 */
#define Q31_INV 4.65661287e-10f /* 2^-31 */
#define Q15_INV 3.05175781e-5f  /* 2^-15 */
#define LIMIT_Q31_LSB 7168.0f   /* 2^-19 + 2^-20 (RM) + 2^-21 (float reference) */
#define LIMIT_Q15_LSB 66560.0f  /* 2^-15 (RM, q1.15) + 2^-21, in q1.31 LSB */
#define MODULUS_Q31 0x7FFFFFFFUL
#define MODULUS_Q15 0x7FFF
#define RESULT_TIMEOUT_MS 2U /* 6 CORDIC clocks; 2 ms only bounds a stopped clock */

static CORDIC_ContextTypeDef s_ctx;

static void Configure(uint32_t size, uint32_t writes, uint32_t reads)
{
    CORDIC_ConfigTypeDef cfg;

    cfg.function = CORDIC_FUNC_COSINE;
    cfg.precision = 6U; /* 24 iterations: best residual error (RM0440 Table 118) */
    cfg.scale = 0U;     /* must be 0 for the circular functions */
    cfg.arg_size = size;
    cfg.res_size = size;
    cfg.arg_writes = writes;
    cfg.res_reads = reads;
    EX_CHECK(CORDIC_Config(&s_ctx, &cfg));
}

/* One calculation: write the arguments (starts it), then poll the result with a bound. */
static void Calculate(uint32_t wdata1, uint32_t wdata2, uint32_t *rdata1, uint32_t *rdata2)
{
    EX_CHECK(CORDIC_TryWrite(&s_ctx, wdata1, wdata2));
    EX_WAIT(CORDIC_TryRead(&s_ctx, rdata1, rdata2), RESULT_TIMEOUT_MS);
}

static int32_t AngleQ31(uint32_t k)
{
    return (int32_t)((k << 24U) ^ 0x80000000UL); /* k * 2^24 - 2^31 as two's complement */
}

static float Max(float a, float b)
{
    return (a > b) ? a : b;
}

static void PrintResult(const char *name, float max_lsb, float limit)
{
    Ex_Print(name);
    Ex_Print(" max error ");
    Ex_PrintU32((uint32_t)max_lsb);
    Ex_Print(" q1.31 LSB (limit ");
    Ex_PrintU32((uint32_t)limit);
    if (max_lsb > limit)
    {
        Ex_Print(")  FAIL\r\n");
        Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__);
    }
    Ex_Print(")  PASS\r\n");
}

static void SweepQ31(void)
{
    const float modulus = (float)MODULUS_Q31 * Q31_INV;
    float max_err = 0.0f;
    uint32_t k;

    Configure(CORDIC_SIZE_32BIT, 2U, 2U);
    for (k = 0U; k < ANGLES; k++)
    {
        int32_t angle = AngleQ31(k);
        float theta = (float)angle * (PI_F * Q31_INV);
        uint32_t r_cos = 0U;
        uint32_t r_sin = 0U;

        Calculate((uint32_t)angle, MODULUS_Q31, &r_cos, &r_sin);
        max_err = Max(max_err, fabsf(((float)(int32_t)r_cos * Q31_INV) - (cosf(theta) * modulus)));
        max_err = Max(max_err, fabsf(((float)(int32_t)r_sin * Q31_INV) - (sinf(theta) * modulus)));
        if ((k % 64U) == 0U)
        {
            Ex_Print("  angle ");
            Ex_PrintI32((int32_t)(theta * (180.0f / PI_F)));
            Ex_Print(" deg: cos ");
            Ex_PrintI32((int32_t)r_cos);
            Ex_Print(", sin ");
            Ex_PrintI32((int32_t)r_sin);
            Ex_Print(" (q1.31)\r\n");
        }
    }
    PrintResult("q1.31 cos/sin, 256 angles,", max_err * Q31_F, LIMIT_Q31_LSB);
}

static void SweepQ15(void)
{
    const float modulus = (float)MODULUS_Q15 * Q15_INV;
    float max_err = 0.0f;
    uint32_t k;

    Configure(CORDIC_SIZE_16BIT, 1U, 1U);
    for (k = 0U; k < ANGLES; k++)
    {
        int16_t angle = (int16_t)(AngleQ31(k) / 65536); /* exact: k * 2^8 - 2^15 */
        float theta = (float)angle * (PI_F * Q15_INV);
        uint32_t wdata = 0U;
        uint32_t rdata = 0U;
        int16_t c = 0;
        int16_t s = 0;

        EX_CHECK(CORDIC_PackQ15(angle, (int16_t)MODULUS_Q15, &wdata));
        Calculate(wdata, 0U, &rdata, (uint32_t *)0); /* wdata2 ignored, one result word */
        EX_CHECK(CORDIC_UnpackQ15(rdata, &c, &s));
        max_err = Max(max_err, fabsf(((float)c * Q15_INV) - (cosf(theta) * modulus)));
        max_err = Max(max_err, fabsf(((float)s * Q15_INV) - (sinf(theta) * modulus)));
    }
    PrintResult("q1.15 cos/sin, 256 angles,", max_err * Q31_F, LIMIT_Q15_LSB);
}

static void Timing(void)
{
    volatile float sink = 0.0f; /* keeps the software loop from being optimized away */
    uint32_t t0;
    uint32_t cyc_cordic;
    uint32_t cyc_libm;
    uint32_t k;
    uint32_t r1 = 0U;
    uint32_t r2 = 0U;

    /* DWT cycle counter: Cortex-M4 core register, no eSPL driver (direct access). */
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;

    Configure(CORDIC_SIZE_32BIT, 2U, 2U);
    t0 = DWT->CYCCNT;
    for (k = 0U; k < ANGLES; k++)
    {
        Calculate((uint32_t)AngleQ31(k), MODULUS_Q31, &r1, &r2);
    }
    cyc_cordic = DWT->CYCCNT - t0;

    t0 = DWT->CYCCNT;
    for (k = 0U; k < ANGLES; k++)
    {
        float theta = (float)AngleQ31(k) * (PI_F * Q31_INV);

        sink = sink + cosf(theta) + sinf(theta);
    }
    cyc_libm = DWT->CYCCNT - t0;
    (void)sink;

    Ex_Print("per cos+sin pair: CORDIC via driver ");
    Ex_PrintU32(cyc_cordic / ANGLES);
    Ex_Print(" cycles, cosf+sinf ");
    Ex_PrintU32(cyc_libm / ANGLES);
    Ex_Print(" cycles (HCLK ");
    Ex_PrintU32(SystemCoreClock / 1000000UL);
    Ex_Print(" MHz)\r\n");
}

int main(void)
{
    Ex_Init();
    Ex_SystemClock170MHz();
    Ex_Print("\r\nCORDIC_SinCos: CORDIC cos/sin vs cosf/sinf\r\n");

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_CORDIC)); /* caller duty: AHB clock first */
    EX_CHECK(CORDIC_ContextInit(&s_ctx));

    SweepQ31();
    SweepQ15();
    Timing();
    Ex_Print("all PASS\r\n");

    for (;;)
    {
        Ex_LedToggle(); /* slow blink: every check passed (a FAIL stops in Ex_Fatal) */
        Ex_DelayMs(1000U);
    }
}
