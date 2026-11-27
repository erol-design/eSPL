/* COMP driver, v0.7c (Docs/v0.7_COMP_CONTRACT.md). COMP1 / COMP2. No static state, no waits. Classes (METHOD 1.12): argument
 * checks and the "wrong state" checks on software-written bits (EN, LOCK, INMSEL, SCALEN, BRGEN, WINMODE) are SPL_REQUIRE
 * (FULL only). CFGRx is read-modify-write; ICFR gets exactly the channel's flag bit; COMP_OR holds only AFOP. */
#define SPL_LIBRARY_BUILD 1
#include <stddef.h>
#include "stm32h7_comp.h"

#define COMP_CFG_MASK                                                                               \
    (COMP_CFGRx_INPSEL_Msk | COMP_CFGRx_INMSEL_Msk | COMP_CFGRx_HYST_Msk | COMP_CFGRx_POLARITY_Msk | \
     COMP_CFGRx_BLANKING_Msk | COMP_CFGRx_PWRMODE_Msk | COMP_CFGRx_ITEN_Msk | COMP_CFGRx_SCALEN_Msk | \
     COMP_CFGRx_BRGEN_Msk | COMP_CFGRx_WINMODE_Msk)
#define COMP_AFOP_MAX 0x7FFU

static uint32_t Comp_Valid(const COMP_TypeDef *comp)
{
    return ((comp == COMP1) || (comp == COMP2)) ? 1U : 0U;
}

static COMP_TypeDef *Comp_Other(const COMP_TypeDef *comp)
{
    return (comp == COMP1) ? COMP2 : COMP1;
}

/* INMSEL of a register word. */
static uint32_t Comp_Inm(uint32_t cfgr)
{
    return (cfgr & COMP_CFGRx_INMSEL_Msk) >> COMP_CFGRx_INMSEL_Pos;
}

/* Scaler rule over the union of both channels (the scaler is shared): input_minus 0..3 needs the scaler, 0..2 the bridge.
 * It also refuses a configuration that removes a bit that the other ENABLED channel relies on. */
static uint32_t Comp_ScalerOk(const COMP_TypeDef *comp, const COMP_ConfigTypeDef *cfg)
{
    uint32_t other = Comp_Other(comp)->CFGR;
    uint32_t scal = (((cfg->scaler != 0U) || ((other & COMP_CFGRx_SCALEN) != 0U)) ? 1U : 0U);
    uint32_t brg = (((cfg->bridge != 0U) || ((other & COMP_CFGRx_BRGEN) != 0U)) ? 1U : 0U);
    uint32_t oinm = Comp_Inm(other);
    uint32_t ok = 1U;

    if ((cfg->input_minus <= 3U) && (scal == 0U))
    {
        ok = 0U;
    }
    if ((cfg->input_minus <= 2U) && (brg == 0U))
    {
        ok = 0U;
    }
    if ((other & COMP_CFGRx_EN) != 0U)
    {
        if ((oinm <= 3U) && (scal == 0U))
        {
            ok = 0U;
        }
        if ((oinm <= 2U) && (brg == 0U))
        {
            ok = 0U;
        }
    }
    return ok;
}

/* COMP1 INPSEL feeds COMP2 in window mode: no change under a running COMP2 in WINMODE. */
static uint32_t Comp_WinOk(const COMP_TypeDef *comp, const COMP_ConfigTypeDef *cfg)
{
    uint32_t c2 = COMP2->CFGR;
    uint32_t cur = (COMP1->CFGR & COMP_CFGRx_INPSEL_Msk) >> COMP_CFGRx_INPSEL_Pos;

    if ((comp == COMP1) && ((c2 & (COMP_CFGRx_WINMODE | COMP_CFGRx_EN)) == (COMP_CFGRx_WINMODE | COMP_CFGRx_EN)) &&
        (cfg->input_plus != cur))
    {
        return 0U;
    }
    return 1U;
}

SPL_Status COMP_Config(COMP_TypeDef *comp, const COMP_ConfigTypeDef *config)
{
    uint32_t cfgr;

    SPL_REQUIRE(Comp_Valid(comp) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(config != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((config->input_plus <= 1U) && (config->input_minus <= 7U), SPL_ERR_PARAM);
    SPL_REQUIRE((config->hysteresis <= 3U) && (config->polarity <= 1U), SPL_ERR_PARAM);
    SPL_REQUIRE(config->blanking <= COMP_BLANKING_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE((config->power_mode <= 3U) && (config->interrupt_enable <= 1U), SPL_ERR_PARAM);
    SPL_REQUIRE((config->scaler <= 1U) && (config->bridge <= 1U), SPL_ERR_PARAM);
    SPL_REQUIRE(config->window <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE((config->window == 0U) || (comp == COMP2), SPL_ERR_PARAM);
    SPL_REQUIRE((comp->CFGR & (COMP_CFGRx_LOCK | COMP_CFGRx_EN)) == 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Comp_ScalerOk(comp, config) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Comp_WinOk(comp, config) != 0U, SPL_ERR_STATE);
    cfgr = ((uint32_t)config->input_plus << COMP_CFGRx_INPSEL_Pos) | ((uint32_t)config->input_minus << COMP_CFGRx_INMSEL_Pos) |
           ((uint32_t)config->hysteresis << COMP_CFGRx_HYST_Pos) | ((uint32_t)config->polarity << COMP_CFGRx_POLARITY_Pos) |
           ((uint32_t)config->blanking << COMP_CFGRx_BLANKING_Pos) | ((uint32_t)config->power_mode << COMP_CFGRx_PWRMODE_Pos) |
           ((uint32_t)config->interrupt_enable << COMP_CFGRx_ITEN_Pos) | ((uint32_t)config->scaler << COMP_CFGRx_SCALEN_Pos) |
           ((uint32_t)config->bridge << COMP_CFGRx_BRGEN_Pos) | ((uint32_t)config->window << COMP_CFGRx_WINMODE_Pos);
    comp->CFGR = (comp->CFGR & ~COMP_CFG_MASK) | cfgr;
    return SPL_OK;
}

SPL_Status COMP_Enable(COMP_TypeDef *comp)
{
    SPL_REQUIRE(Comp_Valid(comp) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((comp->CFGR & COMP_CFGRx_LOCK) == 0U, SPL_ERR_STATE);
    comp->CFGR |= COMP_CFGRx_EN;
    return SPL_OK;
}

SPL_Status COMP_Disable(COMP_TypeDef *comp)
{
    SPL_REQUIRE(Comp_Valid(comp) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((comp->CFGR & COMP_CFGRx_LOCK) == 0U, SPL_ERR_STATE);
    comp->CFGR &= ~COMP_CFGRx_EN;
    return SPL_OK;
}

SPL_Status COMP_GetOutput(COMP_TypeDef *comp, uint32_t *value)
{
    SPL_REQUIRE(Comp_Valid(comp) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(value != NULL, SPL_ERR_PARAM);
    *value = ((COMP12->SR & ((comp == COMP1) ? COMP_SR_C1VAL : COMP_SR_C2VAL)) != 0U) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status COMP_GetFlag(COMP_TypeDef *comp, uint32_t *flag)
{
    SPL_REQUIRE(Comp_Valid(comp) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(flag != NULL, SPL_ERR_PARAM);
    *flag = ((COMP12->SR & ((comp == COMP1) ? COMP_SR_C1IF : COMP_SR_C2IF)) != 0U) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status COMP_ClearFlag(COMP_TypeDef *comp)
{
    SPL_REQUIRE(Comp_Valid(comp) != 0U, SPL_ERR_PARAM);
    COMP12->ICFR = (comp == COMP1) ? COMP_ICFR_C1IF : COMP_ICFR_C2IF;
    return SPL_OK;
}

SPL_Status COMP_ITConfig(COMP_TypeDef *comp, uint32_t enable)
{
    SPL_REQUIRE(Comp_Valid(comp) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(enable <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE((comp->CFGR & COMP_CFGRx_LOCK) == 0U, SPL_ERR_STATE);
    if (enable != 0U)
    {
        comp->CFGR |= COMP_CFGRx_ITEN;
    }
    else
    {
        comp->CFGR &= ~COMP_CFGRx_ITEN;
    }
    return SPL_OK;
}

SPL_Status COMP_SetOutputSource(COMP_TypeDef *comp, uint32_t mask)
{
    SPL_REQUIRE(Comp_Valid(comp) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(mask <= COMP_AFOP_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE(((COMP1->CFGR | COMP2->CFGR) & COMP_CFGRx_LOCK) == 0U, SPL_ERR_STATE);
    COMP12->OR = mask;
    return SPL_OK;
}

SPL_Status COMP_GetOutputSource(COMP_TypeDef *comp, uint32_t *mask)
{
    SPL_REQUIRE(Comp_Valid(comp) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(mask != NULL, SPL_ERR_PARAM);
    *mask = COMP12->OR & COMP_AFOP_MAX;
    return SPL_OK;
}

SPL_Status COMP_Lock(COMP_TypeDef *comp)
{
    SPL_REQUIRE(Comp_Valid(comp) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((comp->CFGR & COMP_CFGRx_EN) != 0U, SPL_ERR_STATE);
    comp->CFGR |= COMP_CFGRx_LOCK;
    return SPL_OK;
}

SPL_Status COMP_GetLockState(COMP_TypeDef *comp, uint32_t *locked)
{
    SPL_REQUIRE(Comp_Valid(comp) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(locked != NULL, SPL_ERR_PARAM);
    *locked = ((comp->CFGR & COMP_CFGRx_LOCK) != 0U) ? 1U : 0U;
    return SPL_OK;
}
