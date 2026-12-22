/* Quadrature encoder driver, see Inc/m460_eqei.h and Docs/v0.1_EQEI_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_eqei.h"
#include "m460_priv.h"

#define EQEI_INVERT_ALL (EQEI_INVERT_A | EQEI_INVERT_B | EQEI_INVERT_INDEX)
#define EQEI_MODE_COMPARE 2U /* counts 0..CNTMAX; without it 0..0xFFFFFFFF */

/* Events 0..3 have their interrupt enables in CTL in another order, 16 and 17 in CTL2 in place. */
#define EQEI_CTL2_EVENTS (EQEI_FLAG_PHASE | EQEI_FLAG_UNIT)
M460_STATIC_ASSERT(EQEI_CTL2_EVENTS == (EQEI_CTL2_PHEIEN_Msk | EQEI_CTL2_UTIEIEN_Msk), eqei_ctl2);

/* SPL_OK; PARAM: not an EQEI instance; STATE: its module clock is off. */
static SPL_Status EQEI_Check(const EQEI_T *eqei)
{
    uint32_t clock;

    if (eqei == EQEI0)
    {
        clock = CLK_APBCLK1_EQEI0CKEN_Msk;
    }
    else if (eqei == EQEI1)
    {
        clock = CLK_APBCLK1_EQEI1CKEN_Msk;
    }
    else if (eqei == EQEI2)
    {
        clock = CLK_APBCLK1_EQEI2CKEN_Msk;
    }
    else if (eqei == EQEI3)
    {
        clock = CLK_APBCLK1_EQEI3CKEN_Msk;
    }
    else
    {
        return SPL_ERR_PARAM;
    }
    return ((CLK->APBCLK1 & clock) != 0U) ? SPL_OK : SPL_ERR_STATE;
}

static uint32_t EQEI_ControlBits(const EQEI_InitTypeDef *cfg)
{
    uint32_t bits = EQEI_CTL_CHAEN_Msk | EQEI_CTL_CHBEN_Msk | cfg->filter | cfg->invert;
    uint32_t mode = cfg->resolution;

    if (cfg->maximum != 0xFFFFFFFFU)
    {
        mode += EQEI_MODE_COMPARE;
    }
    bits |= mode << EQEI_CTL_MODE_Pos;
    if (cfg->index != EQEI_INDEX_OFF)
    {
        bits |= EQEI_CTL_IDXEN_Msk;
    }
    if ((cfg->index == EQEI_INDEX_LATCH) || (cfg->index == EQEI_INDEX_LATCH_RELOAD))
    {
        bits |= EQEI_CTL_IDXLATEN_Msk;
    }
    if (cfg->index >= EQEI_INDEX_RELOAD)
    {
        bits |= EQEI_CTL_IDXRLDEN_Msk;
    }
    bits |= ((cfg->interrupts & EQEI_FLAG_INDEX) != 0U) ? EQEI_CTL_IDXIEN_Msk : 0U;
    bits |= ((cfg->interrupts & EQEI_FLAG_COMPARE) != 0U) ? EQEI_CTL_CMPIEN_Msk : 0U;
    bits |= ((cfg->interrupts & EQEI_FLAG_WRAP) != 0U) ? EQEI_CTL_OVUNIEN_Msk : 0U;
    bits |= ((cfg->interrupts & EQEI_FLAG_DIRECTION) != 0U) ? EQEI_CTL_DIRIEN_Msk : 0U;
    return bits;
}

SPL_Status EQEI_StructInit(EQEI_InitTypeDef *cfg)
{
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    cfg->resolution = EQEI_RESOLUTION_X4;
    cfg->filter = EQEI_FILTER_DIV1;
    cfg->invert = 0U;
    cfg->swap = 0U;
    cfg->maximum = 0xFFFFFFFFU;
    cfg->index = EQEI_INDEX_OFF;
    cfg->unitClocks = 0U;
    cfg->interrupts = 0U;
    return SPL_OK;
}

SPL_Status EQEI_Init(EQEI_T *eqei, const EQEI_InitTypeDef *cfg)
{
    uint32_t control;
    uint32_t control2;

    M460_REQUIRE_OK(EQEI_Check(eqei));
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    if ((cfg->resolution > EQEI_RESOLUTION_X2) || (cfg->swap > 1U) ||
        ((cfg->filter > EQEI_FILTER_DIV64) && (cfg->filter != EQEI_FILTER_OFF)) ||
        ((cfg->invert & ~EQEI_INVERT_ALL) != 0U) || (cfg->maximum == 0U) ||
        (cfg->index > EQEI_INDEX_LATCH_RELOAD) || (cfg->unitClocks == 1U) ||
        ((cfg->interrupts & ~EQEI_EVENTS_ALL) != 0U))
    {
        return SPL_ERR_PARAM; /* would reach other fields, or a counter that stands still */
    }
    if ((eqei->CTL & EQEI_CTL_QEIEN_Msk) != 0U)
    {
        return SPL_ERR_STATE; /* counting: the position would be lost, CNT is not writable */
    }
    control = EQEI_ControlBits(cfg);
    control2 = cfg->swap | (cfg->interrupts & EQEI_CTL2_EVENTS);
    eqei->CTL = 0U; /* interrupt enables and the old compare function off first */
    eqei->CTL2 = 0U;
    eqei->CNT = 0U;
    eqei->CNTMAX = cfg->maximum;
    eqei->UTCNT = 0U;
    if (cfg->unitClocks != 0U)
    {
        control2 |= EQEI_CTL2_UTHOLDEN_Msk;
        eqei->UTCMP = cfg->unitClocks - 1U;
    }
    eqei->STATUS = EQEI_EVENTS_ALL; /* write-1-to-clear: old events, before the enables */
    eqei->CTL2 = control2;
    eqei->CTL = control;
    if ((eqei->CTL != control) || (eqei->CTL2 != control2) || (eqei->CNTMAX != cfg->maximum))
    {
        eqei->CTL = 0U;
        eqei->CTL2 = 0U;
        eqei->CNTMAX = 0U; /* EQEI_Enable, EQEI_SetCount, EQEI_SetCompare: STATE */
        return SPL_ERR_HW; /* configuration not taken */
    }
    return SPL_OK;
}

SPL_Status EQEI_Enable(EQEI_T *eqei)
{
    M460_REQUIRE_OK(EQEI_Check(eqei));
    if (eqei->CNTMAX == 0U)
    {
        return SPL_ERR_STATE; /* no good EQEI_Init: the counter could not leave 0 */
    }
    if ((eqei->CTL2 & EQEI_CTL2_UTHOLDEN_Msk) != 0U)
    {
        eqei->UTCNT = 0U;
        eqei->CTL2 |= EQEI_CTL2_UTEN_Msk;
    }
    eqei->CTL |= EQEI_CTL_QEIEN_Msk;
    return SPL_OK;
}

SPL_Status EQEI_Disable(EQEI_T *eqei)
{
    M460_REQUIRE_OK(EQEI_Check(eqei));
    eqei->CTL &= ~EQEI_CTL_QEIEN_Msk;
    eqei->CTL2 &= ~EQEI_CTL2_UTEN_Msk;
    return SPL_OK;
}

SPL_Status EQEI_SetCount(EQEI_T *eqei, uint32_t count)
{
    M460_REQUIRE_OK(EQEI_Check(eqei));
    if (eqei->CNTMAX == 0U)
    {
        return SPL_ERR_STATE; /* no good EQEI_Init */
    }
    if (count > eqei->CNTMAX)
    {
        return SPL_ERR_PARAM; /* outside the cycle: the counter would run to 0xFFFFFFFF */
    }
    if ((eqei->CTL & EQEI_CTL_QEIEN_Msk) != 0U)
    {
        return SPL_ERR_STATE; /* the chip ignores the write */
    }
    eqei->CNT = count;
    return SPL_OK;
}

SPL_Status EQEI_GetCount(EQEI_T *eqei, uint32_t *count)
{
    M460_REQUIRE_OK(EQEI_Check(eqei));
    SPL_REQUIRE(count != NULL, SPL_ERR_PARAM);
    *count = eqei->CNT;
    return SPL_OK;
}

SPL_Status EQEI_GetHold(EQEI_T *eqei, uint32_t *count)
{
    M460_REQUIRE_OK(EQEI_Check(eqei));
    SPL_REQUIRE(count != NULL, SPL_ERR_PARAM);
    *count = eqei->CNTHOLD;
    return SPL_OK;
}

SPL_Status EQEI_GetIndexLatch(EQEI_T *eqei, uint32_t *count)
{
    M460_REQUIRE_OK(EQEI_Check(eqei));
    SPL_REQUIRE(count != NULL, SPL_ERR_PARAM);
    *count = eqei->CNTLATCH;
    return SPL_OK;
}

SPL_Status EQEI_SetCompare(EQEI_T *eqei, uint32_t count)
{
    M460_REQUIRE_OK(EQEI_Check(eqei));
    if (eqei->CNTMAX == 0U)
    {
        return SPL_ERR_STATE; /* no good EQEI_Init */
    }
    if (count > eqei->CNTMAX)
    {
        return SPL_ERR_PARAM; /* never reached */
    }
    eqei->CNTCMP = count;
    eqei->CTL |= EQEI_CTL_CMPEN_Msk;
    return SPL_OK;
}

SPL_Status EQEI_ReadFlags(EQEI_T *eqei, uint32_t *flags)
{
    M460_REQUIRE_OK(EQEI_Check(eqei));
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    *flags = eqei->STATUS & (EQEI_EVENTS_ALL | EQEI_FLAG_UP);
    return SPL_OK;
}

SPL_Status EQEI_ClearFlags(EQEI_T *eqei, uint32_t flags)
{
    M460_REQUIRE_OK(EQEI_Check(eqei));
    if ((flags == 0U) || ((flags & ~EQEI_EVENTS_ALL) != 0U))
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    eqei->STATUS = flags; /* write-1-to-clear: direct write */
    (void)eqei->STATUS;   /* read-back: the clear has reached the register (METHOD 1.7) */
    return SPL_OK;
}
