/* Analog comparator driver, see Inc/m460_acmp.h and Docs/v0.1_ACMP_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_acmp.h"
#include "m460_priv.h"

/* Fields of the reference register for the first comparator of a unit; the second one 16 up. */
#define ACMP_REFERENCE_FIELDS                                                                      \
    ((uint32_t)(ACMP_VREF_CRV0SEL_Msk | ACMP_VREF_CRV0SSEL_Msk | ACMP_VREF_CRV0EN_Msk))

/* Control register after a failed ACMP_Init: the window latch alone. The driver never sets this bit
 * otherwise. What it does in a comparator that is off is not in the TRM. */
#define ACMP_CONTROL_FAILED ((uint32_t)ACMP_CTL_WLATEN_Msk)

M460_STATIC_ASSERT(ACMP_VREF_CRV1SEL_Pos == (ACMP_VREF_CRV0SEL_Pos + 16U), acmp_reference_pos);
M460_STATIC_ASSERT(ACMP_VREF_CRV1EN_Pos == (ACMP_VREF_CRV0EN_Pos + 16U), acmp_reference_enable);

static ACMP_T *ACMP_Unit(uint32_t comparator)
{
    return (comparator < 2U) ? ACMP01 : ACMP23;
}

static uint32_t ACMP_ClockOn(uint32_t comparator)
{
    return (comparator < 2U) ? (CLK->APBCLK0 & CLK_APBCLK0_ACMP01CKEN_Msk)
                             : (CLK->APBCLK2 & CLK_APBCLK2_ACMP23CKEN_Msk);
}

/* Control bits of a filter: 0 off, 1..7 the code for 1..64 clocks; 0xFFFFFFFF for a number that
 * does not exist. */
static uint32_t ACMP_FilterBits(uint32_t clocks)
{
    uint32_t code = 0U;

    if (clocks == 0U)
    {
        return 0U;
    }
    if (clocks > 64U)
    {
        return 0xFFFFFFFFU;
    }
    while ((1UL << code) < clocks)
    {
        code++;
    }
    if ((1UL << code) != clocks)
    {
        return 0xFFFFFFFFU;
    }
    return ((code + 1U) << ACMP_CTL_FILTSEL_Pos) | ACMP_CTL_OUTSEL_Msk;
}

SPL_Status ACMP_StructInit(ACMP_InitTypeDef *cfg)
{
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    cfg->positive = 0U;
    cfg->negative = ACMP_NEGATIVE_REFERENCE;
    cfg->referenceSource = ACMP_REFERENCE_FROM_AVDD;
    cfg->reference = 32U;
    cfg->hysteresis = 20U;
    cfg->speed = ACMP_SPEED_MEDIUM;
    cfg->filterClocks = 0U;
    cfg->inverted = 0U;
    cfg->edge = ACMP_EDGE_BOTH;
    return SPL_OK;
}

SPL_Status ACMP_Init(uint32_t comparator, const ACMP_InitTypeDef *cfg)
{
    ACMP_T *unit;
    uint32_t n = comparator & 1U;
    uint32_t control;
    uint32_t divider = 0U;

    if (comparator >= ACMP_COUNT)
    {
        return SPL_ERR_PARAM; /* another comparator */
    }
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(ACMP_ClockOn(comparator) != 0U, SPL_ERR_STATE);
    control = ACMP_FilterBits(cfg->filterClocks);
    if ((cfg->positive > 3U) || (cfg->negative > ACMP_NEGATIVE_DAC) ||
        (cfg->referenceSource > ACMP_REFERENCE_FROM_VREF) ||
        (cfg->reference > ACMP_REFERENCE_MAX) ||
        ((cfg->hysteresis != 0U) && (cfg->hysteresis != 20U) && (cfg->hysteresis != 40U)) ||
        (cfg->speed > ACMP_SPEED_HIGH) || (control == 0xFFFFFFFFU) || (cfg->inverted > 1U) ||
        (cfg->edge > ACMP_EDGE_FALLING))
    {
        return SPL_ERR_PARAM; /* other fields, or the reference of the other comparator */
    }
    unit = ACMP_Unit(comparator);
    if ((unit->CTL[n] & ACMP_CTL_ACMPEN_Msk) != 0U)
    {
        return SPL_ERR_STATE; /* its output may hold a brake */
    }
    control |= (cfg->positive << ACMP_CTL_POSSEL_Pos) | (cfg->negative << ACMP_CTL_NEGSEL_Pos) |
               ((cfg->hysteresis / 10U) << ACMP_CTL_HYSSEL_Pos) |
               (cfg->speed << ACMP_CTL_MODESEL_Pos) | (cfg->inverted << ACMP_CTL_ACMPOINV_Pos) |
               (cfg->edge << ACMP_CTL_INTPOL_Pos);
    if (cfg->negative == ACMP_NEGATIVE_REFERENCE)
    {
        divider = ACMP_VREF_CRV0EN_Msk | (cfg->referenceSource << ACMP_VREF_CRV0SSEL_Pos) |
                  cfg->reference;
    }
    unit->CTL[n] = control;
    unit->VREF = (unit->VREF & ~(ACMP_REFERENCE_FIELDS << (16U * n))) | (divider << (16U * n));
    unit->STATUS = (uint32_t)ACMP_STATUS_ACMPIF0_Msk << n; /* write-1-to-clear */
    if ((unit->CTL[n] != control) ||
        ((unit->VREF & (ACMP_REFERENCE_FIELDS << (16U * n))) != (divider << (16U * n))))
    {
        unit->CTL[n] = ACMP_CONTROL_FAILED;                  /* off; ACMP_Enable: STATE */
        unit->VREF &= ~(ACMP_REFERENCE_FIELDS << (16U * n)); /* divider off; SetReference: STATE */
        return SPL_ERR_HW;                                   /* configuration not taken */
    }
    return SPL_OK;
}

SPL_Status ACMP_Enable(uint32_t comparator)
{
    volatile uint32_t *control;

    if (comparator >= ACMP_COUNT)
    {
        return SPL_ERR_PARAM; /* another comparator */
    }
    SPL_REQUIRE(ACMP_ClockOn(comparator) != 0U, SPL_ERR_STATE);
    control = &ACMP_Unit(comparator)->CTL[comparator & 1U];
    if ((*control & ACMP_CONTROL_FAILED) != 0U)
    {
        return SPL_ERR_STATE; /* the last ACMP_Init failed */
    }
    *control |= ACMP_CTL_ACMPEN_Msk;
    return SPL_OK;
}

SPL_Status ACMP_Disable(uint32_t comparator)
{
    if (comparator >= ACMP_COUNT)
    {
        return SPL_ERR_PARAM; /* another comparator */
    }
    SPL_REQUIRE(ACMP_ClockOn(comparator) != 0U, SPL_ERR_STATE);
    ACMP_Unit(comparator)->CTL[comparator & 1U] &= ~(ACMP_CTL_ACMPEN_Msk | ACMP_CTL_ACMPIE_Msk);
    return SPL_OK;
}

SPL_Status ACMP_SetReference(uint32_t comparator, uint32_t reference)
{
    ACMP_T *unit;
    uint32_t shift = 16U * (comparator & 1U);

    if ((comparator >= ACMP_COUNT) || (reference > ACMP_REFERENCE_MAX))
    {
        return SPL_ERR_PARAM; /* the source bit, or another comparator */
    }
    SPL_REQUIRE(ACMP_ClockOn(comparator) != 0U, SPL_ERR_STATE);
    unit = ACMP_Unit(comparator);
    if ((unit->VREF & ((uint32_t)ACMP_VREF_CRV0EN_Msk << shift)) == 0U)
    {
        return SPL_ERR_STATE; /* no effect on the input in use */
    }
    unit->VREF = (unit->VREF & ~((uint32_t)ACMP_VREF_CRV0SEL_Msk << shift)) | (reference << shift);
    return SPL_OK;
}

SPL_Status ACMP_EnableInterrupt(uint32_t comparator)
{
    ACMP_T *unit;

    if (comparator >= ACMP_COUNT)
    {
        return SPL_ERR_PARAM; /* another comparator */
    }
    SPL_REQUIRE(ACMP_ClockOn(comparator) != 0U, SPL_ERR_STATE);
    unit = ACMP_Unit(comparator);
    if ((unit->CTL[comparator & 1U] & ACMP_CTL_ACMPEN_Msk) == 0U)
    {
        return SPL_ERR_STATE; /* the start of the comparator would raise it */
    }
    unit->STATUS = (uint32_t)ACMP_STATUS_ACMPIF0_Msk << (comparator & 1U); /* write-1-to-clear */
    unit->CTL[comparator & 1U] |= ACMP_CTL_ACMPIE_Msk;
    return SPL_OK;
}

SPL_Status ACMP_DisableInterrupt(uint32_t comparator)
{
    if (comparator >= ACMP_COUNT)
    {
        return SPL_ERR_PARAM; /* another comparator */
    }
    SPL_REQUIRE(ACMP_ClockOn(comparator) != 0U, SPL_ERR_STATE);
    ACMP_Unit(comparator)->CTL[comparator & 1U] &= ~ACMP_CTL_ACMPIE_Msk;
    return SPL_OK;
}

SPL_Status ACMP_Read(uint32_t comparator, uint32_t *output, uint32_t *edge)
{
    uint32_t status;

    if (comparator >= ACMP_COUNT)
    {
        return SPL_ERR_PARAM; /* another comparator */
    }
    SPL_REQUIRE((output != NULL) && (edge != NULL), SPL_ERR_PARAM);
    SPL_REQUIRE(ACMP_ClockOn(comparator) != 0U, SPL_ERR_STATE);
    status = ACMP_Unit(comparator)->STATUS >> (comparator & 1U);
    *output = (status >> ACMP_STATUS_ACMPO0_Pos) & 1U;
    *edge = status & ACMP_STATUS_ACMPIF0_Msk;
    return SPL_OK;
}

SPL_Status ACMP_ClearFlag(uint32_t comparator)
{
    ACMP_T *unit;

    if (comparator >= ACMP_COUNT)
    {
        return SPL_ERR_PARAM; /* the flag of another comparator */
    }
    SPL_REQUIRE(ACMP_ClockOn(comparator) != 0U, SPL_ERR_STATE);
    unit = ACMP_Unit(comparator);
    unit->STATUS = (uint32_t)ACMP_STATUS_ACMPIF0_Msk << (comparator & 1U); /* write-1-to-clear */
    (void)unit->STATUS; /* the write has arrived when the handler returns */
    return SPL_OK;
}
