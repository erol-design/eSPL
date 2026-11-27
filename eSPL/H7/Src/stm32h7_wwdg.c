/* Window watchdog WWDG1 driver (Docs/v0.4B_CRC_WDG_CONTRACT.md, RM0433 Rev 9 section 44).
 * No static state, no waits. Register logic derived from RM0433 (the G4 WWDG driver was the
 * structural model only).
 * Classes (METHOD 1.11): the confirmation key and the WDGA / WW1RSC flag guards of the irreversible
 * WWDG_Start (K) and the read-back results of WWDG_Start / WWDG_EnableEarlyWakeup (R) are plain
 * returns at every level; every range check and the clock / WW1RSC / started state checks of the
 * other APIs are SPL_REQUIRE (V, FULL only; provisional user decision D-2).
 * Structural masks at EVERY level (contract review K-1, O-1): every value written to CR / CFR is
 * masked with its field mask, so WDGA, EWI and the reserved bits are only set by the one API that
 * owns them (WDGA: WWDG_Start; EWI: WWDG_EnableEarlyWakeup). WDGA is written only in WWDG_Start. */
/* Library unit: spl_check.h link guard reference is produced here too (CHECK_LEVEL.md 3.2). */
#define SPL_LIBRARY_BUILD 1
#include "stm32h7_wwdg.h"

#define WWDG_TB_MASK 0x7U
#define WWDG_US_PER_S 1000000ULL
#define WWDG_PRESCALER_BASE 4096ULL /* RM0433 44.3.4: (PCLK / 4096) / 2^WDGTB */
#define WWDG_T_LOW_MASK 0x3FU

/* Pure helpers (Tools/pure_checks.txt): plain register reads, no side effect. */

/* RCC_APB3ENR.WWDG1EN (RM0433 8.7.44). */
static uint32_t Wwdg_ClockOn(void)
{
    return ((RCC->APB3ENR & RCC_APB3ENR_WWDG1EN) != 0U) ? 1U : 0U;
}

/* RCC_GCR.WW1RSC (RM0433 8.7.37, ES0392 2.2.1). */
static uint32_t Wwdg_ScopeSet(void)
{
    return ((RCC->GCR & RCC_GCR_WW1RSC) != 0U) ? 1U : 0U;
}

/* WWDG_CR.WDGA. */
static uint32_t Wwdg_Started(void)
{
    return ((WWDG1->CR & WWDG_CR_WDGA) != 0U) ? 1U : 0U;
}

SPL_Status WWDG_Init(uint32_t timebase, uint32_t window)
{
    SPL_REQUIRE(timebase <= WWDG_TIMEBASE_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE((window >= WWDG_WINDOW_MIN) && (window <= WWDG_WINDOW_MAX), SPL_ERR_PARAM);
    SPL_REQUIRE(Wwdg_ClockOn() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Wwdg_ScopeSet() != 0U, SPL_ERR_STATE);
    /* EWI is rs (write once): kept as read, never set here. The masks hold at every level: an
     * unmasked window >= 0x200 would set EWI, a timebase > 7 would set reserved bits. */
    WWDG1->CFR = (WWDG1->CFR & WWDG_CFR_EWI) | ((timebase & WWDG_TB_MASK) << WWDG_CFR_WDGTB_Pos) |
                 (window & WWDG_CFR_W);
    return SPL_OK;
}

SPL_Status WWDG_EnableEarlyWakeup(void)
{
    SPL_REQUIRE(Wwdg_ClockOn() != 0U, SPL_ERR_STATE);
    WWDG1->CFR = WWDG1->CFR | WWDG_CFR_EWI; /* rs bit: set only; the other fields are plain rw */
    if ((WWDG1->CFR & WWDG_CFR_EWI) == 0U)
    {
        return SPL_ERR_HW; /* R: the write was not accepted (e.g. clock off at FAST) */
    }
    return SPL_OK;
}

SPL_Status WWDG_Start(uint32_t counter, uint32_t confirm)
{
    if (confirm != WWDG_START_CONFIRM)
    {
        return SPL_ERR_PARAM; /* K: irreversible start, every level */
    }
    if (Wwdg_Started() != 0U)
    {
        return SPL_ERR_STATE; /* K: a second start is a feed: outside the window it resets */
    }
    if (Wwdg_ScopeSet() == 0U)
    {
        return SPL_ERR_STATE; /* K: ES0392 2.2.1, WW1RSC must be 1 before the start */
    }
    SPL_REQUIRE((counter >= WWDG_COUNTER_MIN) && (counter <= WWDG_COUNTER_MAX), SPL_ERR_PARAM);
    SPL_REQUIRE(Wwdg_ClockOn() != 0U, SPL_ERR_STATE);
    /* The only WDGA write of the library; the counter is masked at every level. */
    WWDG1->CR = WWDG_CR_WDGA | (counter & WWDG_CR_T);
    if (Wwdg_Started() == 0U)
    {
        /* R: the write was not accepted (clock off at FAST): never a silent OK */
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status WWDG_Refresh(uint32_t counter)
{
    SPL_REQUIRE((counter >= WWDG_COUNTER_MIN) && (counter <= WWDG_COUNTER_MAX), SPL_ERR_PARAM);
    SPL_REQUIRE(Wwdg_ClockOn() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Wwdg_Started() != 0U, SPL_ERR_STATE);
    /* (CR & WDGA) keeps WDGA as it is; the mask keeps the caller's bit 7 out: a feed can never
     * start the watchdog, at any level. No window check (D-1, provisional). */
    WWDG1->CR = (WWDG1->CR & WWDG_CR_WDGA) | (counter & WWDG_CR_T);
    return SPL_OK;
}

SPL_Status WWDG_GetCounter(uint32_t *counter)
{
    SPL_REQUIRE(counter != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Wwdg_ClockOn() != 0U, SPL_ERR_STATE);
    *counter = WWDG1->CR & WWDG_CR_T;
    return SPL_OK;
}

SPL_Status WWDG_IsStarted(uint8_t *started)
{
    SPL_REQUIRE(started != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Wwdg_ClockOn() != 0U, SPL_ERR_STATE);
    *started = (uint8_t)Wwdg_Started();
    return SPL_OK;
}

SPL_Status WWDG_GetEarlyWakeupFlag(uint8_t *flag)
{
    SPL_REQUIRE(flag != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Wwdg_ClockOn() != 0U, SPL_ERR_STATE);
    *flag = ((WWDG1->SR & WWDG_SR_EWIF) != 0U) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status WWDG_ClearEarlyWakeupFlag(void)
{
    SPL_REQUIRE(Wwdg_ClockOn() != 0U, SPL_ERR_STATE);
    /* EWIF is rc_w0 and the only flag: 0 clears, 1 would be a no-op. METHOD 1.7: the
     * side-effect-free read back makes sure the clear has reached the peripheral. */
    WWDG1->SR = 0U;
    (void)WWDG1->SR;
    return SPL_OK;
}

SPL_Status WWDG_CalcTimeoutUs(uint32_t pclk_hz, uint32_t timebase, uint32_t counter,
                              uint32_t *timeout_us)
{
    uint64_t t;
    uint32_t steps;

    SPL_REQUIRE(pclk_hz != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(timebase <= WWDG_TIMEBASE_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE((counter >= WWDG_COUNTER_MIN) && (counter <= WWDG_COUNTER_MAX), SPL_ERR_PARAM);
    SPL_REQUIRE(timeout_us != NULL, SPL_ERR_PARAM);
    steps = (counter & WWDG_T_LOW_MASK) + 1U;
    t = WWDG_PRESCALER_BASE << timebase;
    t = (t * (uint64_t)steps * WWDG_US_PER_S) / pclk_hz;
    SPL_REQUIRE(t <= (uint64_t)UINT32_MAX, SPL_ERR_PARAM);
    *timeout_us = (uint32_t)t;
    return SPL_OK;
}
