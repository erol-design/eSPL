/* DLYB driver, v0.8 (Docs/v0.8_QUADSPI_DLYB_CONTRACT.md). Three instances. No static state, no waits. Classes (METHOD 1.12): the
 * instance and argument checks and the STATE answers on software bits (SEN, DEN) are SPL_REQUIRE (FULL only); the QUADSPI busy
 * answer, the length-valid answer and the period answer are plain returns. UNIT and SEL are written only with SEN = 1 (RM 24.3.3). */
#define SPL_LIBRARY_BUILD 1
#include <stddef.h>
#include "stm32h7_dlyb.h"

#define DLYB_UNIT_MAX 127U
#define DLYB_SEL_MAX 12U
#define DLYB_LNG_MASK 0xFFFU

/* PURE CHECK: instance address test. */
static uint32_t Dlyb_Valid(const DLYB_TypeDef *instance)
{
    return ((instance == DLYB_QUADSPI) || (instance == DLYB_SDMMC1) || (instance == DLYB_SDMMC2)) ? 1U : 0U;
}

/* 1 when instance is the QUADSPI delay block and the QUADSPI is mid-command (SR.BUSY = 1): DEN / SEN changes would cut or shift
 * its clock (HW-804). The QUADSPI registers are readable whenever the DLYB ones are (one clock enable, QSPIEN). */
static uint32_t Dlyb_QspiBusy(const DLYB_TypeDef *instance)
{
    /* free-running clock mode (CCR.FRCM) is the tuning clock: BUSY = 1 there does not block (HW-801) */
    return ((instance == DLYB_QUADSPI) && ((QUADSPI->SR & QUADSPI_SR_BUSY) != 0U) && ((QUADSPI->CCR & QUADSPI_CCR_FRCM) == 0U))
               ? 1U
               : 0U;
}

SPL_Status DLYB_Enable(DLYB_TypeDef *instance)
{
    SPL_REQUIRE(Dlyb_Valid(instance) != 0U, SPL_ERR_PARAM);
    if (Dlyb_QspiBusy(instance) != 0U)
    {
        return SPL_ERR_STATE;
    }
    instance->CR |= DLYB_CR_DEN;
    return SPL_OK;
}

SPL_Status DLYB_Disable(DLYB_TypeDef *instance)
{
    SPL_REQUIRE(Dlyb_Valid(instance) != 0U, SPL_ERR_PARAM);
    if (Dlyb_QspiBusy(instance) != 0U)
    {
        return SPL_ERR_STATE;
    }
    instance->CR = 0U;
    return SPL_OK;
}

SPL_Status DLYB_BeginTuning(DLYB_TypeDef *instance)
{
    SPL_REQUIRE(Dlyb_Valid(instance) != 0U, SPL_ERR_PARAM);
    if (Dlyb_QspiBusy(instance) != 0U)
    {
        return SPL_ERR_STATE;
    }
    instance->CR = DLYB_CR_DEN | DLYB_CR_SEN;
    instance->CFGR = (instance->CFGR & DLYB_CFGR_UNIT_Msk) | (DLYB_SEL_MAX << DLYB_CFGR_SEL_Pos);
    return SPL_OK;
}

SPL_Status DLYB_SetUnit(DLYB_TypeDef *instance, uint32_t unit)
{
    SPL_REQUIRE(Dlyb_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(unit <= DLYB_UNIT_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE((instance->CR & DLYB_CR_SEN) != 0U, SPL_ERR_STATE);
    instance->CFGR = (instance->CFGR & DLYB_CFGR_SEL_Msk) | (unit << DLYB_CFGR_UNIT_Pos);
    return SPL_OK;
}

SPL_Status DLYB_PollLength(DLYB_TypeDef *instance, uint32_t *lng)
{
    uint32_t cfgr;

    SPL_REQUIRE(Dlyb_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(lng != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((instance->CR & DLYB_CR_SEN) != 0U, SPL_ERR_STATE);
    cfgr = instance->CFGR;
    if ((cfgr & DLYB_CFGR_LNGF) == 0U)
    {
        return SPL_BUSY;
    }
    *lng = (cfgr & DLYB_CFGR_LNG_Msk) >> DLYB_CFGR_LNG_Pos;
    return SPL_OK;
}

SPL_Status DLYB_CalcPeriodUnits(uint32_t lng, uint32_t *n)
{
    uint32_t i;
    uint32_t top = 0U;

    SPL_REQUIRE(lng <= DLYB_LNG_MASK, SPL_ERR_PARAM);
    SPL_REQUIRE(n != NULL, SPL_ERR_PARAM);
    /* RM0433 24.3.4 step 4: LNG[10:0] > 0 and (LNG[11] or LNG[10]) not both set (HW-803). */
    if (((lng & 0x7FFU) == 0U) || ((lng & 0xC00U) == 0xC00U))
    {
        return SPL_ERR_STATE;
    }
    /* Step 5: the highest N in 0..10 with LNG[N] = 1. */
    for (i = 0U; i <= 10U; i++)
    {
        if ((lng & (1UL << i)) != 0U)
        {
            top = i;
        }
    }
    *n = top;
    return SPL_OK;
}

SPL_Status DLYB_SetPhase(DLYB_TypeDef *instance, uint32_t sel)
{
    SPL_REQUIRE(Dlyb_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(sel <= DLYB_SEL_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE((instance->CR & DLYB_CR_SEN) != 0U, SPL_ERR_STATE);
    instance->CFGR = (instance->CFGR & DLYB_CFGR_UNIT_Msk) | (sel << DLYB_CFGR_SEL_Pos);
    return SPL_OK;
}

SPL_Status DLYB_EndTuning(DLYB_TypeDef *instance)
{
    uint32_t cr;

    SPL_REQUIRE(Dlyb_Valid(instance) != 0U, SPL_ERR_PARAM);
    cr = instance->CR;
    SPL_REQUIRE((cr & DLYB_CR_DEN) != 0U, SPL_ERR_STATE);
    if ((cr & DLYB_CR_SEN) == 0U)
    {
        return SPL_OK;
    }
    if (Dlyb_QspiBusy(instance) != 0U)
    {
        return SPL_ERR_STATE;
    }
    instance->CR = DLYB_CR_DEN;
    return SPL_OK;
}

SPL_Status DLYB_GetConfig(DLYB_TypeDef *instance, DLYB_ConfigTypeDef *cfg)
{
    uint32_t cr;
    uint32_t cfgr;

    SPL_REQUIRE(Dlyb_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    cr = instance->CR;
    cfgr = instance->CFGR;
    cfg->den = ((cr & DLYB_CR_DEN) != 0U) ? 1U : 0U;
    cfg->sen = ((cr & DLYB_CR_SEN) != 0U) ? 1U : 0U;
    cfg->unit = (cfgr & DLYB_CFGR_UNIT_Msk) >> DLYB_CFGR_UNIT_Pos;
    cfg->sel = (cfgr & DLYB_CFGR_SEL_Msk) >> DLYB_CFGR_SEL_Pos;
    cfg->lngf = ((cfgr & DLYB_CFGR_LNGF) != 0U) ? 1U : 0U;
    cfg->lng = (cfgr & DLYB_CFGR_LNG_Msk) >> DLYB_CFGR_LNG_Pos;
    return SPL_OK;
}
