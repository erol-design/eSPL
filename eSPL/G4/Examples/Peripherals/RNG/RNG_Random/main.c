/* SPDX-License-Identifier: MIT */
/* RNG_Random: 625 words (20 000 bits) from the true random number generator, with two simple
 * sanity checks:
 *   - monobit test of FIPS 140-2: the number of ones in 20 000 bits lies in 9726..10274;
 *   - continuous test: no two consecutive 32-bit words are equal.
 * These checks catch a stuck or broken entropy source; they do not certify entropy.
 * The time from RNGEN = 1 to the first word and the average time per word are printed too
 * (DWT cycle counter at HCLK).
 *
 * Clock: the RNG kernel clock comes from the 48 MHz selector CLK48 (RCC_CCIPR.CLK48SEL, shared
 * with USB), here from the HSI48 RC oscillator; SYSCLK stays HSI16 16 MHz. HSI48 is switched on
 * and polled (bounded) before it is selected. With clock error detection on (CED = 0) the RNG
 * clock must be above HCLK / 32: 48 MHz > 0.5 MHz (16 MHz HCLK), and still true at 170 MHz
 * (5.3 MHz). A product with USB would trim HSI48 with the CRS; the RNG does not need it.
 *
 * Shows: the caller duties of the RNG driver: kernel clock source, AHB clock, clock error
 * detection configured while RNGEN = 0 (RNG_ClockErrorDetectionConfig returns STATE otherwise),
 * a bounded poll of RNG_TryRead. Seed and clock errors are reported, not hidden: on SPL_ERR_HW
 * the example prints the SECS / SEIS / CECS / CEIS bits and stops. A product would discard the
 * words of that run, call RNG_SeedErrorRecover (seed error) or fix the clock and call
 * RNG_ClearClockError (clock error), log the event and use new words only after OK. */
#include "ex_board.h"

#define WORDS 625U /* 20 000 bits */
#define MONOBIT_MIN 9726U
#define MONOBIT_MAX 10274U
#define WORD_TIMEOUT_MS 10U /* microseconds per word; the first one after the source start-up */

static void PrintErrors(uint32_t errors)
{
    Ex_Print("RNG error flags ");
    Ex_PrintHex(errors);
    if ((errors & RNG_SR_SECS) != 0U)
    {
        Ex_Print(" SECS(seed error now)");
    }
    if ((errors & RNG_SR_SEIS) != 0U)
    {
        Ex_Print(" SEIS(seed error seen)");
    }
    if ((errors & RNG_SR_CECS) != 0U)
    {
        Ex_Print(" CECS(clock error now)");
    }
    if ((errors & RNG_SR_CEIS) != 0U)
    {
        Ex_Print(" CEIS(clock error seen)");
    }
    Ex_Print("\r\n");
}

static uint32_t ReadWord(void)
{
    uint32_t value = 0U;
    uint32_t errors = 0U;
    uint32_t t0 = Ex_Millis();
    SPL_Status st = RNG_TryRead(&value);

    while (st == SPL_WOULD_BLOCK) /* DRDY = 0: the next word is still being conditioned */
    {
        if (Ex_Expired(t0, WORD_TIMEOUT_MS) != 0U)
        {
            /* RNG clock stopped or RNGEN = 0: never wait without a bound. */
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
        st = RNG_TryRead(&value);
    }
    if (st == SPL_ERR_HW)
    {
        EX_CHECK(RNG_GetErrors(&errors));
        PrintErrors(errors);
    }
    EX_CHECK(st); /* SPL_ERR_HW stops here: the error stays visible */
    return value;
}

static uint32_t Ones(uint32_t v)
{
    uint32_t n = 0U;

    while (v != 0U)
    {
        v &= v - 1U;
        n++;
    }
    return n;
}

int main(void)
{
    uint32_t hz = 0U;
    uint32_t ones = 0U;
    uint32_t repeats = 0U;
    uint32_t prev = 0U;
    uint32_t first[4] = {0U, 0U, 0U, 0U};
    uint32_t t_en;
    uint32_t t_first = 0U;
    uint32_t t_last;
    uint32_t i;
    uint8_t ready = 0U;

    Ex_Init();
    Ex_Print("\r\nRNG_Random: 20000 bits from the RNG\r\n");

    /* Kernel clock: HSI48 on, ready, then selected for CLK48 (the source must run first). */
    EX_CHECK(RCC_StartOsc(RCC_OSC_HSI48));
    EX_WAIT_FLAG(RCC_GetOscReady(RCC_OSC_HSI48, &ready), ready, 10U);
    EX_CHECK(RCC_SetKernelClock(RCC_KERNEL_CLK48, RCC_KCLK_HSI48));
    EX_CHECK(RCC_GetKernelClock(RCC_KERNEL_CLK48, EX_HSE_HZ, &hz));
    Ex_Print("RNG kernel clock ");
    Ex_PrintU32(hz);
    Ex_Print(" Hz, HCLK ");
    Ex_PrintU32(SystemCoreClock);
    Ex_Print(" Hz\r\n");
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_RNG));

    /* CED may change only while RNGEN = 0: disable first (reset state, stated explicitly). */
    EX_CHECK(RNG_Disable());
    EX_CHECK(RNG_ClockErrorDetectionConfig(1U));

    /* DWT cycle counter (Cortex-M4 core register, no eSPL driver) for the timing print. */
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0U;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
    t_en = DWT->CYCCNT;
    EX_CHECK(RNG_Enable());

    for (i = 0U; i < WORDS; i++)
    {
        uint32_t v = ReadWord();

        if (i == 0U)
        {
            t_first = DWT->CYCCNT;
        }
        if (i < 4U)
        {
            first[i] = v; /* printed after the run: console output would distort the timing */
        }
        if ((i != 0U) && (v == prev))
        {
            repeats++;
        }
        prev = v;
        ones += Ones(v);
    }
    t_last = DWT->CYCCNT;
    EX_CHECK(RNG_Disable());

    for (i = 0U; i < 4U; i++)
    {
        Ex_Print("  ");
        Ex_PrintHex(first[i]);
        Ex_Print("\r\n");
    }
    Ex_Print("first word ");
    Ex_PrintU32((t_first - t_en) * 1000UL / (SystemCoreClock / 1000000UL));
    Ex_Print(" ns after RNGEN, then ");
    Ex_PrintU32(((t_last - t_first) / (WORDS - 1U)) * 1000UL / (SystemCoreClock / 1000000UL));
    Ex_Print(" ns per word (incl. the checks)\r\n");
    Ex_Print("ones ");
    Ex_PrintU32(ones);
    Ex_Print(" of 20000 (9726..10274), repeated words ");
    Ex_PrintU32(repeats);
    if ((ones < MONOBIT_MIN) || (ones > MONOBIT_MAX) || (repeats != 0U))
    {
        Ex_Print("  FAIL\r\n");
        Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__);
    }
    Ex_Print("  PASS\r\n");

    for (;;)
    {
        Ex_LedToggle(); /* slow blink: both checks passed (a FAIL stops in Ex_Fatal) */
        Ex_DelayMs(1000U);
    }
}
