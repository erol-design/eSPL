/* True random number generator RNG driver (Docs/v0.4B_RNG_RAMECC_CONTRACT.md, RM0433 Rev 9 section
 * 34). No static state, no waits. Port structure from the G4 driver (eSPL G4 stm32g4_rng.c); the
 * register logic is derived from RM0433 (H743 RNG has CR / SR / DR only).
 * Classes (METHOD 1.11): the argument checks, the RNG bus clock check and the RNGEN checks are
 * SPL_REQUIRE (V, FULL only; the RNGEN checks are provisional user decisions UD-3 c / UD-4); the
 * hardware results (SEIS / SECS / CEIS / CECS, DRDY, DR = 0, the SEIS / SECS check after the
 * recovery) are plain returns at every level. Register accesses are 32 bit only (RM0433 34.2).
 * Read side effect: RNG_DR is read by RNG_TryRead and RNG_ClearSeedErrorFlag only. rc_w0 SR bits
 * (SEIS, CEIS) are cleared with a direct assignment, never with a read-modify-write. */
/* Library unit: spl_check.h link guard reference is produced here too (CHECK_LEVEL.md 3.2). */
#define SPL_LIBRARY_BUILD 1
#include "stm32h7_rng.h"

/* CR bits the driver writes (reserved bits are written 0: "must be kept at reset value"). */
#define RNG_CR_KEEP_CED_IE (RNG_CR_CED | RNG_CR_IE)
#define RNG_CR_KEEP_IE_EN (RNG_CR_IE | RNG_CR_RNGEN)
#define RNG_CR_KEEP_CED_EN (RNG_CR_CED | RNG_CR_RNGEN)
/* SR errors that make DR unusable at once; CECS counts only while CED = 0 (RM0433 34.7.2). */
#define RNG_SR_FATAL (RNG_SR_SEIS | RNG_SR_SECS | RNG_SR_CEIS)
#define RNG_SR_SEED (RNG_SR_SEIS | RNG_SR_SECS)

/* Pure helper (Tools/pure_checks.txt): plain register read, no side effect. */

/* RCC_AHB2ENR.RNGEN (RM0433 8.7.42). */
static uint32_t Rng_ClockOn(void)
{
    return ((RCC->AHB2ENR & RCC_AHB2ENR_RNGEN) != 0U) ? 1U : 0U;
}

SPL_Status RNG_ClockErrorDetectionConfig(uint8_t enable)
{
    SPL_REQUIRE(enable <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(Rng_ClockOn() != 0U, SPL_ERR_STATE);
    /* provisional UD-4: RNGEN = 1 is a validation (RM0433 34.7.1: CED does not change on the fly)
     */
    SPL_REQUIRE((RNG->CR & RNG_CR_RNGEN) == 0U, SPL_ERR_STATE);
    /* CED polarity: enable = 1 -> CED = 0 (detection on). IE is kept; RNGEN is 0 here. */
    RNG->CR = (RNG->CR & RNG_CR_KEEP_IE_EN) | ((enable != 0U) ? 0U : RNG_CR_CED);
    return SPL_OK;
}

SPL_Status RNG_Enable(void)
{
    SPL_REQUIRE(Rng_ClockOn() != 0U, SPL_ERR_STATE);
    RNG->CR = (RNG->CR & RNG_CR_KEEP_CED_IE) | RNG_CR_RNGEN;
    return SPL_OK;
}

SPL_Status RNG_Disable(void)
{
    SPL_REQUIRE(Rng_ClockOn() != 0U, SPL_ERR_STATE);
    RNG->CR = RNG->CR & RNG_CR_KEEP_CED_IE;
    return SPL_OK;
}

SPL_Status RNG_InterruptConfig(uint8_t enable)
{
    SPL_REQUIRE(enable <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(Rng_ClockOn() != 0U, SPL_ERR_STATE);
    RNG->CR = (RNG->CR & RNG_CR_KEEP_CED_EN) | ((enable != 0U) ? RNG_CR_IE : 0U);
    return SPL_OK;
}

SPL_Status RNG_TryRead(uint32_t *value)
{
    uint32_t sr;
    uint32_t data;

    SPL_REQUIRE(value != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Rng_ClockOn() != 0U, SPL_ERR_STATE);
    sr = RNG->SR; /* one snapshot: every decision below uses this value */
    /* R (RM0433 34.3.5): DR must not be read while a seed or clock error flag is set. SEIS = 1 with
     * SECS = 0 (recovered) is an error too: the buffer may hold a word made before the fault. */
    if ((sr & RNG_SR_FATAL) != 0U)
    {
        return SPL_ERR_HW;
    }
    /* CECS is valid only while CED = 0 (RM0433 34.7.2); CR is read only when CECS is set. */
    if (((sr & RNG_SR_CECS) != 0U) && ((RNG->CR & RNG_CR_CED) == 0U))
    {
        return SPL_ERR_HW;
    }
    /* DRDY = 0: WOULD_BLOCK, also with RNGEN = 0 (the buffer keeps working, RM0433 34.3.8 and
     * 34.7.2; "no more data" cannot be proven, so never STATE). */
    if ((sr & RNG_SR_DRDY) == 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    data = RNG->DR;
    /* R: DR = 0 with DRDY = 1 is a seed error between the SR and the DR read (RM0433 34.7.3). The
     * zero word is consumed; it was never valid data (no data is lost). */
    if (data == 0U)
    {
        return SPL_ERR_HW;
    }
    *value = data;
    return SPL_OK;
}

SPL_Status RNG_GetErrorFlags(uint32_t *errors)
{
    SPL_REQUIRE(errors != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Rng_ClockOn() != 0U, SPL_ERR_STATE);
    *errors = RNG->SR & RNG_ERRORS_ALL; /* raw: CECS is not masked with CED */
    return SPL_OK;
}

SPL_Status RNG_ClearClockErrorFlag(void)
{
    SPL_REQUIRE(Rng_ClockOn() != 0U, SPL_ERR_STATE);
    /* rc_w0: CEIS = 0 clears it, SEIS = 1 keeps it; SECS / CECS / DRDY are read only. */
    RNG->SR = RNG_SR_SEIS;
    (void)RNG->SR; /* METHOD 1.7: the clear has reached the peripheral before return */
    return SPL_OK;
}

SPL_Status RNG_ClearSeedErrorFlag(void)
{
    uint32_t i;
    uint32_t sr;
    volatile uint32_t discard;

    SPL_REQUIRE(Rng_ClockOn() != 0U, SPL_ERR_STATE);
    /* provisional UD-3 c: no new word is produced with RNGEN = 0; "recovered" would be false */
    SPL_REQUIRE((RNG->CR & RNG_CR_RNGEN) != 0U, SPL_ERR_STATE);
    sr = RNG->SR;
    if ((sr & RNG_SR_SEED) == 0U)
    {
        return SPL_OK; /* R: nothing to recover, nothing written */
    }
    /* RM0433 34.3.7 step 1: clear SEIS by writing 0 (CEIS = 1 keeps the clock error flag). */
    RNG->SR = RNG_SR_CEIS;
    /* Step 2: read and discard 12 words to clean the pipeline (fixed count: no DRDY wait; with
     * DRDY = 0 the DR reads 0, the buffer is already empty). */
    for (i = 0U; i < RNG_RECOVERY_DISCARD_WORDS; i++)
    {
        discard = RNG->DR;
    }
    (void)discard;
    /* Step 3: SEIS must still be 0; SECS too (provisional UD-3 a: a persistent fault keeps it). */
    sr = RNG->SR;
    if ((sr & RNG_SR_SEED) != 0U)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}
