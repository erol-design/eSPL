/* SPDX-License-Identifier: MIT */
/* CORDIC_PhaseMagnitude: the CORDIC PHASE function returns atan2(y, x) and the magnitude
 * sqrt(x^2 + y^2) of a vector in one calculation (Cartesian to polar, for example for I/Q
 * samples, field-oriented motor control or a resolver). Three parts:
 *   1. Sweep: 64 vectors of length 0.8 around the circle, compared with atan2f / sqrtf.
 *   2. Small vectors: the same sweep at length 0.01, printed as information only. RM0440 Table
 *      118 note 2: the phase precision holds for modulus > 0.5 and drops in proportion to the
 *      magnitude (quantization of x and y), so scale small vectors up before the call.
 *   3. Integer vectors: int16 values (for example ADC or encoder counts) placed in q1.31 by a
 *      left shift of 16 (value / 32768), Pythagorean triples with known magnitude; the magnitude
 *      is shifted back and must equal the exact integer, the phase is printed in millidegrees.
 *
 * Numbers: FUNC = PHASE, ARG1 = x, ARG2 = y (q1.31, both written), RES1 = phase / pi (q1.31,
 * 0x80000000 = -pi), RES2 = magnitude (q1.31). The magnitude must stay below 1 (caller scaling);
 * here at most 0.8. PRECISION 6 (24 iterations): RM0440 Table 118 residual error 2^-19 plus up to
 * 2^-20 rounding = 6144 q1.31 LSB; the float reference adds up to about 600 LSB (atan2f / sqrtf
 * and the float conversions), so the PASS limit is 7168 LSB for phase / pi and for magnitude.
 * Sweep angles are (k + 0.5) * 2 pi / 64: no vector lies on the negative x axis, where +pi and
 * -pi are the same direction but differ by 2 in phase / pi (atan2f returns +pi, the CORDIC may
 * return -pi). SYSCLK = HCLK = 170 MHz (Ex_SystemClock170MHz), only for the run time.
 *
 * Shows: caller scaling (arguments in range, phase result multiplied by pi, magnitude shifted
 * back); both arguments written with CORDIC_TryWrite and both results read with one bounded
 * CORDIC_TryRead poll; the precision limit for small vectors. A FAIL prints and stops. */
#include <math.h>
#include "ex_board.h"

#define VECTORS 64U
#define PI_F 3.14159265358979f
#define Q31_F 2147483648.0f     /* 2^31 */
#define Q31_INV 4.65661287e-10f /* 2^-31 */
#define LIMIT_Q31_LSB 7168.0f   /* 2^-19 + 2^-20 (RM) + 2^-21 (float reference) */
#define RESULT_TIMEOUT_MS 2U

static CORDIC_ContextTypeDef s_ctx;

typedef struct
{
    float phase; /* max error of phase / pi */
    float mag;   /* max error of the magnitude */
} ErrorTypeDef;

static int32_t ToQ31(float v)
{
    return (int32_t)lrintf(v * Q31_F); /* |v| <= 0.8: no overflow */
}

/* One PHASE calculation: x, y in; phase / pi and magnitude out (q1.31). */
static void Polar(int32_t x, int32_t y, int32_t *phase, int32_t *mag)
{
    uint32_t r1 = 0U;
    uint32_t r2 = 0U;

    EX_CHECK(CORDIC_TryWrite(&s_ctx, (uint32_t)x, (uint32_t)y));
    EX_WAIT(CORDIC_TryRead(&s_ctx, &r1, &r2), RESULT_TIMEOUT_MS);
    *phase = (int32_t)r1;
    *mag = (int32_t)r2;
}

static void Sweep(float radius, ErrorTypeDef *err)
{
    uint32_t k;

    err->phase = 0.0f;
    err->mag = 0.0f;
    for (k = 0U; k < VECTORS; k++)
    {
        float a = (((float)k + 0.5f) * (2.0f * PI_F / (float)VECTORS)) - PI_F;
        int32_t x = ToQ31(radius * cosf(a));
        int32_t y = ToQ31(radius * sinf(a));
        float xf = (float)x * Q31_INV; /* reference from the quantized arguments */
        float yf = (float)y * Q31_INV;
        int32_t phase = 0;
        int32_t mag = 0;
        float e;

        Polar(x, y, &phase, &mag);
        e = fabsf(((float)phase * Q31_INV) - (atan2f(yf, xf) / PI_F));
        err->phase = (e > err->phase) ? e : err->phase;
        e = fabsf(((float)mag * Q31_INV) - sqrtf((xf * xf) + (yf * yf)));
        err->mag = (e > err->mag) ? e : err->mag;
    }
}

static void PrintErrors(const char *name, const ErrorTypeDef *err)
{
    Ex_Print(name);
    Ex_Print(": max error phase/pi ");
    Ex_PrintU32((uint32_t)(err->phase * Q31_F));
    Ex_Print(", magnitude ");
    Ex_PrintU32((uint32_t)(err->mag * Q31_F));
    Ex_Print(" q1.31 LSB");
}

static void CheckLimit(uint8_t ok)
{
    if (ok == 0U)
    {
        Ex_Print("  FAIL\r\n");
        Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__);
    }
    Ex_Print("  PASS\r\n");
}

/* int16 vector -> q1.31 (<< 16), magnitude back to int16 units with rounding (>> 16). */
static void IntegerVectors(void)
{
    static const int16_t vec[5][3] = {{3000, 4000, 5000},
                                      {-5000, 12000, 13000},
                                      {7000, -24000, 25000},
                                      {-8000, -15000, 17000},
                                      {20000, 0, 20000}};
    uint32_t i;
    uint8_t ok = 1U;

    for (i = 0U; i < 5U; i++)
    {
        int32_t x = (int32_t)vec[i][0] * 65536;
        int32_t y = (int32_t)vec[i][1] * 65536;
        int32_t phase = 0;
        int32_t mag = 0;
        int32_t mag_int;
        int32_t mdeg;
        int32_t mdeg_ref;
        float mdeg_f;
        float mdeg_ref_f;
        float d;

        Polar(x, y, &phase, &mag);
        mag_int = (mag + 32768) / 65536; /* mag >= 0: rounding division */
        mdeg_f = (float)phase * (Q31_INV * 180000.0f);
        mdeg_ref_f = atan2f((float)vec[i][1], (float)vec[i][0]) * (180000.0f / PI_F);
        mdeg = (int32_t)lrintf(mdeg_f);
        mdeg_ref = (int32_t)lrintf(mdeg_ref_f);
        d = mdeg_f - mdeg_ref_f; /* compared before rounding: rounding alone adds up to 1 mdeg */
        Ex_Print("  (");
        Ex_PrintI32(vec[i][0]);
        Ex_Print(", ");
        Ex_PrintI32(vec[i][1]);
        Ex_Print("): magnitude ");
        Ex_PrintI32(mag_int);
        Ex_Print(" (exact ");
        Ex_PrintI32(vec[i][2]);
        Ex_Print("), phase ");
        Ex_PrintI32(mdeg);
        Ex_Print(" mdeg (atan2f ");
        Ex_PrintI32(mdeg_ref);
        Ex_Print(")\r\n");
        /* 1 mdeg = 2^31 / 180000 = 11930 LSB of phase / pi. Above modulus 0.5 the RM bound is
         * 6144 LSB (0.5 mdeg); (3000, 4000) has modulus 0.153, so the residual error may grow by
         * 0.5 / 0.153 (Table 118 note 2): 4096 * 3.3 + 2048 = 15400 LSB = 1.3 mdeg. 2 mdeg on the
         * unrounded values covers that and the float reference. */
        if ((mag_int != (int32_t)vec[i][2]) || (d > 2.0f) || (d < -2.0f))
        {
            ok = 0U;
        }
    }
    Ex_Print("integer vectors");
    CheckLimit(ok);
}

int main(void)
{
    CORDIC_ConfigTypeDef cfg;
    ErrorTypeDef err;

    Ex_Init();
    Ex_SystemClock170MHz();
    Ex_Print("\r\nCORDIC_PhaseMagnitude: atan2 and magnitude with the CORDIC\r\n");

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_CORDIC)); /* caller duty: AHB clock first */
    EX_CHECK(CORDIC_ContextInit(&s_ctx));
    cfg.function = CORDIC_FUNC_PHASE;
    cfg.precision = 6U; /* best residual error (RM0440 Table 118) */
    cfg.scale = 0U;     /* circular function: SCALE 0 */
    cfg.arg_size = CORDIC_SIZE_32BIT;
    cfg.res_size = CORDIC_SIZE_32BIT;
    cfg.arg_writes = 2U; /* x and y */
    cfg.res_reads = 2U;  /* phase and magnitude */
    EX_CHECK(CORDIC_Config(&s_ctx, &cfg));

    Sweep(0.8f, &err);
    PrintErrors("radius 0.8,  64 vectors", &err);
    CheckLimit(
        (uint8_t)(((err.phase * Q31_F) <= LIMIT_Q31_LSB) && ((err.mag * Q31_F) <= LIMIT_Q31_LSB)));

    Sweep(0.01f, &err);
    PrintErrors("radius 0.01, 64 vectors", &err);
    Ex_Print("  (information: precision drops below modulus 0.5)\r\n");

    IntegerVectors();
    Ex_Print("all PASS\r\n");

    for (;;)
    {
        Ex_LedToggle(); /* slow blink: every check passed (a FAIL stops in Ex_Fatal) */
        Ex_DelayMs(1000U);
    }
}
