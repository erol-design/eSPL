/* CRS driver, v0.11 (Docs/v0.11_USB_CRS_CONTRACT.md), RM0433 Rev 9 section 9. Public contract: stm32h7_crs.h.
 * No static state, no waits. Classes (METHOD 1.12): argument checks and the STATE checks on software bits (CEN, AUTOTRIMEN) are
 * SPL_REQUIRE (FULL only); the answers that report hardware state (SWSYNC pending, ISR flags, CEN as a poll result) are plain
 * returns. CR is stored as (CR & CRS_CR_KEEP) | ...: SWSYNC (self-clearing command) and reserved bits are never written back. */
#define SPL_LIBRARY_BUILD 1
#include <stddef.h>
#include "stm32h7_crs.h"

#define CRS_CR_KEEP (CRS_IT_ALL | CRS_CR_CEN | CRS_CR_AUTOTRIMEN | CRS_CR_TRIM)

#define CRS_SYNCSRC_MIN 1U /* code 0: no source in RM0433 Table 92, no SYNC measured on the card (HW-918) */
#define CRS_SYNCSRC_MAX 3U
#define CRS_SYNCDIV_MAX 7U
#define CRS_RELOAD_MAX 0xFFFFU
#define CRS_FELIM_MAX 255U
#define CRS_OUTRANGE_FACTOR 128U  /* OUTRANGE = 128 * FELIM (RM0433 9.4.4) */
#define CRS_STEP_MAX 100000U       /* 100 % in 0.001 % units */
#define CRS_FELIM_DIVISOR 200000UL /* 100 % (in 0.001 %) * 2 */

/* target / sync as a ratio: sync_hz = 0 and target_hz < sync_hz are not a valid configuration. */
static SPL_Status Crs_Ratio(uint32_t target_hz, uint32_t sync_hz, uint32_t *ratio)
{
    if ((sync_hz == 0U) || (target_hz < sync_hz))
    {
        return SPL_ERR_PARAM;
    }
    *ratio = target_hz / sync_hz;
    return SPL_OK;
}

SPL_Status CRS_CalcReload(uint32_t target_hz, uint32_t sync_hz, uint32_t *reload)
{
    uint32_t ratio = 0U;

    SPL_REQUIRE(reload != NULL, SPL_ERR_PARAM);
    if (Crs_Ratio(target_hz, sync_hz, &ratio) != SPL_OK)
    {
        return SPL_ERR_PARAM;
    }
    if ((ratio - 1U) > CRS_RELOAD_MAX)
    {
        return SPL_ERR_PARAM;
    }
    *reload = ratio - 1U;
    return SPL_OK;
}

SPL_Status CRS_CalcErrorLimit(uint32_t target_hz, uint32_t sync_hz, uint32_t step_milli_pct, uint32_t *error_limit)
{
    uint32_t ratio = 0U;
    uint64_t num;
    uint64_t den;
    uint64_t felim;

    SPL_REQUIRE(error_limit != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(step_milli_pct != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(step_milli_pct <= CRS_STEP_MAX, SPL_ERR_PARAM);
    if (Crs_Ratio(target_hz, sync_hz, &ratio) != SPL_OK)
    {
        return SPL_ERR_PARAM;
    }
    /* FELIM = target / sync * step % / 100 % / 2 from the exact ratio, rounded up (RM0433 9.4.6). */
    num = (uint64_t)target_hz * (uint64_t)step_milli_pct;
    den = (uint64_t)sync_hz * CRS_FELIM_DIVISOR;
    felim = (num + (den - 1UL)) / den;
    if (felim > CRS_FELIM_MAX)
    {
        return SPL_ERR_PARAM;
    }
    *error_limit = (uint32_t)felim;
    return SPL_OK;
}

SPL_Status CRS_Config(const CRS_InitTypeDef *init)
{
    uint32_t cfgr;
    uint32_t cr;

    SPL_REQUIRE(init != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(init->sync_source >= CRS_SYNCSRC_MIN, SPL_ERR_PARAM);
    SPL_REQUIRE(init->sync_source <= CRS_SYNCSRC_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE(init->sync_divider <= CRS_SYNCDIV_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE(init->sync_polarity <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(init->reload <= CRS_RELOAD_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE(init->error_limit != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(init->error_limit <= CRS_FELIM_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE(init->trim <= CRS_TRIM_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE(init->auto_trim <= 1U, SPL_ERR_PARAM);
    /* RM0433 9.4.6: RELOAD must be greater than the OUTRANGE limit. */
    SPL_REQUIRE(init->reload > (CRS_OUTRANGE_FACTOR * init->error_limit), SPL_ERR_PARAM);
    cr = CRS->CR & CRS_CR_KEEP;
    /* RM0433 9.7.2: CFGR is write-protected while CEN = 1 (CEN is set only by software). */
    SPL_REQUIRE((cr & CRS_CR_CEN) == 0U, SPL_ERR_STATE);

    cfgr = (init->sync_polarity << CRS_CFGR_SYNCPOL_Pos) | (init->sync_source << CRS_CFGR_SYNCSRC_Pos) |
           (init->sync_divider << CRS_CFGR_SYNCDIV_Pos) | (init->error_limit << CRS_CFGR_FELIM_Pos) |
           (init->reload << CRS_CFGR_RELOAD_Pos);
    CRS->CFGR = cfgr;

    /* TRIM is read-only while AUTOTRIMEN = 1 (RM0433 9.7.1): leave auto mode first, write TRIM in manual mode, then
     * re-enable auto mode. */
    if ((cr & CRS_CR_AUTOTRIMEN) != 0U)
    {
        cr &= ~CRS_CR_AUTOTRIMEN;
        CRS->CR = cr;
    }
    cr = (cr & ~CRS_CR_TRIM) | (init->trim << CRS_CR_TRIM_Pos);
    CRS->CR = cr;
    if (init->auto_trim != 0U)
    {
        CRS->CR = cr | CRS_CR_AUTOTRIMEN;
    }
    return SPL_OK;
}

SPL_Status CRS_Enable(void)
{
    CRS->CR = (CRS->CR & CRS_CR_KEEP) | CRS_CR_CEN;
    return SPL_OK;
}

SPL_Status CRS_Disable(void)
{
    CRS->CR = CRS->CR & (CRS_CR_KEEP & ~CRS_CR_CEN);
    return SPL_OK;
}

SPL_Status CRS_GenerateSwSync(void)
{
    uint32_t cr = CRS->CR;

    SPL_REQUIRE((cr & CRS_CR_CEN) != 0U, SPL_ERR_STATE);
    /* SWSYNC is cleared by hardware: its state is a hardware answer. */
    if ((cr & CRS_CR_SWSYNC) != 0U)
    {
        return SPL_BUSY;
    }
    CRS->CR = (cr & CRS_CR_KEEP) | CRS_CR_SWSYNC;
    return SPL_OK;
}

SPL_Status CRS_SetAutoTrim(uint8_t enable)
{
    uint32_t cr;

    SPL_REQUIRE(enable <= 1U, SPL_ERR_PARAM);
    cr = CRS->CR & (CRS_CR_KEEP & ~CRS_CR_AUTOTRIMEN);
    if (enable != 0U)
    {
        cr |= CRS_CR_AUTOTRIMEN;
    }
    CRS->CR = cr;
    return SPL_OK;
}

SPL_Status CRS_SetTrim(uint32_t trim)
{
    uint32_t cr;

    SPL_REQUIRE(trim <= CRS_TRIM_MAX, SPL_ERR_PARAM);
    cr = CRS->CR & CRS_CR_KEEP;
    SPL_REQUIRE((cr & CRS_CR_AUTOTRIMEN) == 0U, SPL_ERR_STATE);
    CRS->CR = (cr & ~CRS_CR_TRIM) | (trim << CRS_CR_TRIM_Pos);
    return SPL_OK;
}

SPL_Status CRS_GetTrim(uint32_t *trim)
{
    SPL_REQUIRE(trim != NULL, SPL_ERR_PARAM);
    *trim = (CRS->CR & CRS_CR_TRIM) >> CRS_CR_TRIM_Pos;
    return SPL_OK;
}

SPL_Status CRS_InterruptConfig(uint32_t mask, uint8_t enable)
{
    uint32_t cr;

    SPL_REQUIRE(mask != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((mask & ~CRS_IT_ALL) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(enable <= 1U, SPL_ERR_PARAM);
    cr = CRS->CR & (CRS_CR_KEEP & ~mask);
    if (enable != 0U)
    {
        cr |= mask;
    }
    CRS->CR = cr;
    return SPL_OK;
}

SPL_Status CRS_ClearFlags(uint32_t flags)
{
    SPL_REQUIRE(flags != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((flags & ~CRS_CLEAR_ALL) == 0U, SPL_ERR_PARAM);
    CRS->ICR = flags;
    /* Read back: the clear reaches the peripheral before return (METHOD 1.7). */
    (void)CRS->ISR;
    return SPL_OK;
}

static uint32_t Crs_ReadStatus(CRS_StatusTypeDef *status, uint32_t cr)
{
    uint32_t isr = CRS->ISR;

    status->flags = isr & CRS_FLAGS_ALL;
    status->fecap = (isr & CRS_ISR_FECAP) >> CRS_ISR_FECAP_Pos;
    status->fedir = (isr & CRS_ISR_FEDIR) >> CRS_ISR_FEDIR_Pos;
    status->trim = (cr & CRS_CR_TRIM) >> CRS_CR_TRIM_Pos;
    return isr;
}

SPL_Status CRS_GetStatus(CRS_StatusTypeDef *status)
{
    uint32_t isr;

    SPL_REQUIRE(status != NULL, SPL_ERR_PARAM);
    isr = Crs_ReadStatus(status, CRS->CR);
    if ((isr & CRS_ERRORS_ALL) != 0U)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status CRS_TrySyncOk(CRS_StatusTypeDef *status)
{
    uint32_t cr;
    uint32_t isr;

    SPL_REQUIRE(status != NULL, SPL_ERR_PARAM);
    cr = CRS->CR;
    /* Counter stopped: no SYNC is evaluated, polling cannot help (CEN is a software bit: SPL_REQUIRE, status not filled). */
    SPL_REQUIRE((cr & CRS_CR_CEN) != 0U, SPL_ERR_STATE);
    isr = Crs_ReadStatus(status, cr);
    if ((isr & CRS_ERRORS_ALL) != 0U)
    {
        return SPL_ERR_HW;
    }
    if ((isr & CRS_ISR_SYNCOKF) != 0U)
    {
        return SPL_OK;
    }
    return SPL_WOULD_BLOCK;
}
