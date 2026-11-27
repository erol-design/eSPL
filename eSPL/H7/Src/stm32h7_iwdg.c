/* Independent watchdog IWDG1 driver (Docs/v0.4B_CRC_WDG_CONTRACT.md, RM0433 Rev 9 section 45).
 * No static state, no waits. Register logic derived from RM0433 (the G4 IWDG driver was the
 * structural model only).
 * Classes (METHOD 1.11): the confirmation key (K) and the IWDG_SR busy bits (R: PVU / RVU / WVU
 * drop by themselves) are plain returns at every level; every range check is SPL_REQUIRE (V, FULL
 * only; provisional user decision D-2). Every check happens before the first register write; on
 * error nothing is written. IWDG_KR is write-only and is never read (METHOD 1.4). The keys 0xCCCC
 * (start) and 0x5555 / 0xAAAA are private: 0xCCCC is written only inside IWDG_Start. */
/* Library unit: spl_check.h link guard reference is produced here too (CHECK_LEVEL.md 3.2). */
#define SPL_LIBRARY_BUILD 1
#include "stm32h7_iwdg.h"

#define IWDG_KEY_RELOAD 0xAAAAU /* feed: reload the counter, lock the registers (RM 45.3.6) */
#define IWDG_KEY_ACCESS 0x5555U /* unlock PR / RLR / WINR */
#define IWDG_KEY_START 0xCCCCU  /* start the watchdog (only IWDG_Start writes it) */
#define IWDG_SR_UPDATE (IWDG_SR_PVU | IWDG_SR_RVU | IWDG_SR_WVU)
#define IWDG_PR_FIRST_DIV 4U /* PR = 0: divider 4 */
#define IWDG_PR_SATURATED 6U /* PR 6 and 7 both divide by 256 */
#define IWDG_US_PER_S 1000000ULL

/* Pure helper (Tools/pure_checks.txt): plain register read. */

/* 1 when an update (PVU / RVU / WVU) is still running. */
static uint32_t Iwdg_UpdateBusy(void)
{
    return ((IWDG1->SR & IWDG_SR_UPDATE) != 0U) ? 1U : 0U;
}

SPL_Status IWDG_Start(uint32_t prescaler, uint32_t reload, uint32_t confirm)
{
    if (confirm != IWDG_START_CONFIRM)
    {
        return SPL_ERR_PARAM; /* K: irreversible start, every level */
    }
    SPL_REQUIRE(prescaler <= IWDG_PRESCALER_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE((reload >= 1U) && (reload <= IWDG_RELOAD_MAX), SPL_ERR_PARAM);
    if (Iwdg_UpdateBusy() != 0U)
    {
        return SPL_BUSY; /* R: SR drops by itself */
    }
    /* RM0433 45.3.3 order: start, unlock, PR, RLR (OPEN-1: a configuration before the start is not
     * documented as working). */
    IWDG1->KR = IWDG_KEY_START;
    IWDG1->KR = IWDG_KEY_ACCESS;
    IWDG1->PR = prescaler;
    IWDG1->RLR = reload;
    return SPL_OK;
}

SPL_Status IWDG_SetPrescalerReload(uint32_t prescaler, uint32_t reload)
{
    SPL_REQUIRE(prescaler <= IWDG_PRESCALER_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE((reload >= 1U) && (reload <= IWDG_RELOAD_MAX), SPL_ERR_PARAM);
    if (Iwdg_UpdateBusy() != 0U)
    {
        return SPL_BUSY;
    }
    /* One short sequence, no driver call in between: any other KR write (an ISR feed) breaks it
     * and the PR / RLR writes are ignored silently (contract D-3 provisional: no critical
     * section; IWDG_CheckConfig makes it visible). */
    IWDG1->KR = IWDG_KEY_ACCESS;
    IWDG1->PR = prescaler;
    IWDG1->RLR = reload;
    return SPL_OK;
}

SPL_Status IWDG_SetWindow(uint32_t window)
{
    SPL_REQUIRE((window >= 1U) && (window <= IWDG_WINDOW_OFF), SPL_ERR_PARAM);
    if (Iwdg_UpdateBusy() != 0U)
    {
        return SPL_BUSY;
    }
    IWDG1->KR = IWDG_KEY_ACCESS;
    IWDG1->WINR = window; /* the hardware also reloads the counter with RLR (RM 45.3.3) */
    return SPL_OK;
}

SPL_Status IWDG_Refresh(void)
{
    IWDG1->KR = IWDG_KEY_RELOAD;
    return SPL_OK;
}

SPL_Status IWDG_PollUpdate(void)
{
    return (Iwdg_UpdateBusy() != 0U) ? SPL_BUSY : SPL_OK;
}

SPL_Status IWDG_CheckConfig(uint32_t prescaler, uint32_t reload, uint32_t window)
{
    SPL_REQUIRE(prescaler <= IWDG_PRESCALER_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE((reload >= 1U) && (reload <= IWDG_RELOAD_MAX), SPL_ERR_PARAM);
    SPL_REQUIRE((window >= 1U) && (window <= IWDG_WINDOW_OFF), SPL_ERR_PARAM);
    if (Iwdg_UpdateBusy() != 0U)
    {
        return SPL_BUSY; /* the registers read valid only with PVU = RVU = WVU = 0 */
    }
    /* R: a write ignored by a broken key sequence or a stopped LSI is a hardware event. PR 6 and
     * 7 select the same divider; the comparison is on the field itself. */
    if ((IWDG1->PR & IWDG_PR_PR) != prescaler)
    {
        return SPL_ERR_HW;
    }
    if ((IWDG1->RLR & IWDG_RLR_RL) != reload)
    {
        return SPL_ERR_HW;
    }
    if ((IWDG1->WINR & IWDG_WINR_WIN) != window)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status IWDG_GetOptionStatus(IWDG_OptionStatus *st)
{
    uint32_t optsr;

    SPL_REQUIRE(st != NULL, SPL_ERR_PARAM);
    optsr = FLASH->OPTSR_CUR; /* plain read, no FLASH driver call (contract K-6) */
    st->hardware_mode = ((optsr & FLASH_OPTSR_IWDG1_SW) == 0U) ? 1U : 0U;
    st->run_in_stop = ((optsr & FLASH_OPTSR_FZ_IWDG_STOP) != 0U) ? 1U : 0U;
    st->run_in_standby = ((optsr & FLASH_OPTSR_FZ_IWDG_SDBY) != 0U) ? 1U : 0U;
    st->reserved = 0U;
    return SPL_OK;
}

SPL_Status IWDG_CalcTimeoutUs(uint32_t prescaler, uint32_t reload, uint32_t lsi_hz, uint32_t end,
                              uint32_t *timeout_us)
{
    uint64_t t;
    uint64_t div;
    uint32_t pr_eff;
    uint32_t steps;

    SPL_REQUIRE(prescaler <= IWDG_PRESCALER_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE((reload >= 1U) && (reload <= IWDG_RELOAD_MAX), SPL_ERR_PARAM);
    SPL_REQUIRE(lsi_hz != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(end <= IWDG_TIMEOUT_LONGEST, SPL_ERR_PARAM);
    SPL_REQUIRE(timeout_us != NULL, SPL_ERR_PARAM);
    pr_eff = (prescaler < IWDG_PR_SATURATED) ? prescaler : IWDG_PR_SATURATED;
    steps = (end == IWDG_TIMEOUT_LONGEST) ? (reload + 1U) : reload;
    div = (uint64_t)IWDG_PR_FIRST_DIV << pr_eff;
    t = (div * (uint64_t)steps * IWDG_US_PER_S) / lsi_hz;
    SPL_REQUIRE(t <= (uint64_t)UINT32_MAX, SPL_ERR_PARAM);
    *timeout_us = (uint32_t)t;
    return SPL_OK;
}
