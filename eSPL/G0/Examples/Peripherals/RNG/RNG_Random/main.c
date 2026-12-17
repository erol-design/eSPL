/* SPDX-License-Identifier: MIT */
/* RNG_Random: 625 random words (20 000 bits) from the true random number generator at its
 * validated clock of 48 MHz, with two simple sanity checks:
 *   - monobit test of FIPS 140-2: the number of ones in 20 000 bits lies in 9726..10274;
 *   - no two consecutive words equal (continuous random number test).
 * These checks catch a stuck or broken source; they do not certify entropy.
 *
 * Clock: PLL from HSI16, M 1 x N 12 = VCO 192 MHz, Q / 4 = 48 MHz (only the Q output enabled;
 * SYSCLK stays HSI16), RNG kernel clock = PLLQ, RNGDIV 1.
 * Shows: the caller duties of the RNG driver: kernel clock source and divider (RNGSEL resets to
 * "no clock"), AHB clock, clock error detection configured while RNGEN = 0 (with CED on the RNG
 * clock must exceed HCLK / 32: 48 MHz > 0.5 MHz), and voltage range 1 (the reset value) for the
 * specified entropy. Seed and clock errors are reported, not hidden: on SPL_ERR_HW the example
 * prints the SEIS / CEIS / SECS / CECS bits and stops (a product would use the words only after
 * RNG_SeedErrorRecover / RNG_ClearClockError returned OK, and log the event).
 * SKU: RNG exists on STM32G041 / G061 / G081 / G0C1 only, not on NUCLEO-G0B1RE. */
#include "ex_board.h"

#if SPL_G0_HAS_RNG

#define WORDS 625U /* 20 000 bits */

static void Pll48(void)
{
    RCC_PllConfigTypeDef pll;
    uint8_t ready = 0U;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_PWR)); /* PLL limits depend on PWR_CR1.VOS */
    pll.source = (uint32_t)RCC_PLLSRC_HSI16;
    pll.m = 1U;
    pll.n = 12U; /* VCO 192 MHz */
    pll.p = 2U;  /* P and R stay disabled; their values only need to be legal */
    pll.q = 4U;  /* 48 MHz */
    pll.r = 4U;
    pll.outputs = RCC_PLL_OUT_Q;
    EX_CHECK(RCC_ConfigPll(&pll, 0U));
    EX_CHECK(RCC_EnablePll());
    EX_WAIT_FLAG(RCC_GetPllReady(&ready), ready, 10U);
}

static void PrintErrors(uint32_t errors)
{
    Ex_Print("RNG error ");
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

    while (st == SPL_WOULD_BLOCK) /* a new word takes a few microseconds */
    {
        if (Ex_Expired(t0, 10U) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
        st = RNG_TryRead(&value);
    }
    if (st == SPL_ERR_HW)
    {
        EX_CHECK(RNG_GetErrors(&errors));
        PrintErrors(errors);
    }
    EX_CHECK(st);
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
    uint32_t i;
    uint8_t ok;

    Ex_Init();
    Ex_Print("\r\nRNG_Random: 20000 bits from the RNG\r\n");
    Pll48();
    EX_CHECK(RCC_SetKernelClock(RCC_KERNEL_RNG, RCC_KSRC_PLLQ));
    EX_CHECK(RCC_SetRngDivider(1U));
    EX_CHECK(RCC_GetKernelClock(RCC_KERNEL_RNG, 0U, &hz));
    Ex_Print("RNG clock ");
    Ex_PrintU32(hz);
    Ex_Print(" Hz\r\n");
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_RNG));

    EX_CHECK(RNG_ClockErrorDetectionConfig(1U)); /* only while RNGEN = 0 */
    EX_CHECK(RNG_Enable());

    for (i = 0U; i < WORDS; i++)
    {
        uint32_t v = ReadWord();

        if (i < 4U)
        {
            Ex_Print("  ");
            Ex_PrintHex(v);
            Ex_Print("\r\n");
        }
        if ((i != 0U) && (v == prev))
        {
            repeats++;
        }
        prev = v;
        ones += Ones(v);
    }
    EX_CHECK(RNG_Disable());

    ok = ((ones > 9725U) && (ones < 10275U) && (repeats == 0U)) ? 1U : 0U;
    Ex_Print("ones ");
    Ex_PrintU32(ones);
    Ex_Print(" of 20000 (9726..10274), repeated words ");
    Ex_PrintU32(repeats);
    Ex_Print((ok != 0U) ? "  OK\r\n" : "  FAILED\r\n");

    for (;;)
    {
        Ex_LedToggle(); /* slow blink = all OK, fast blink = a check failed */
        Ex_DelayMs((ok != 0U) ? 1000U : 100U);
    }
}

#else /* SPL_G0_HAS_RNG */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nRNG_Random: needs a SKU with RNG (STM32G041 / G061 / G081 / G0C1)\r\n");
    for (;;)
    {
    }
}

#endif /* SPL_G0_HAS_RNG */
