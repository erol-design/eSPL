/* Digital to analog converter driver, see Inc/m460_dac.h and Docs/v0.1_DAC_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_dac.h"
#include "m460_priv.h"

#define DAC_WIDTH_8 (1UL << DAC_CTL_BWSEL_Pos)
/* Register codes of TRGSEL. */
#define DAC_SELECT_PIN 1U
#define DAC_SELECT_TIMER0 2U

M460_STATIC_ASSERT(DAC_FLAG_UNDERRUN == DAC_STATUS_DMAUDR_Msk, dac_flag_underrun);
M460_STATIC_ASSERT(DAC_FLAG_BUSY == DAC_STATUS_BUSY_Msk, dac_flag_busy);

/* SPL_OK; PARAM: not a DAC instance; STATE: the module clock is off. */
static SPL_Status DAC_Check(const DAC_T *dac)
{
    if ((dac == DAC0) || (dac == DAC1))
    {
        return ((CLK->APBCLK1 & CLK_APBCLK1_DACCKEN_Msk) != 0U) ? SPL_OK : SPL_ERR_STATE;
    }
    return SPL_ERR_PARAM;
}

/* 1: DAC1 in group mode, its control and time registers have no effect (TRM 6.45.5.3). */
static uint32_t DAC_Follows(const DAC_T *dac)
{
    return ((dac == DAC1) && ((DAC0->CTL & DAC_CTL_GRPEN_Msk) != 0U)) ? 1U : 0U;
}

/* Largest code of the width in a control value. */
static uint32_t DAC_MaxCode(uint32_t control)
{
    return ((control & DAC_CTL_BWSEL_Msk) != 0U) ? 0xFFU : 0xFFFU;
}

/* Control bits of a trigger. */
static uint32_t DAC_TriggerBits(uint32_t trigger)
{
    uint32_t bits = 0U;

    if (trigger >= DAC_TRIGGER_TIMER0)
    {
        bits = DAC_CTL_TRGEN_Msk |
               ((trigger - DAC_TRIGGER_TIMER0 + DAC_SELECT_TIMER0) << DAC_CTL_TRGSEL_Pos);
    }
    else if (trigger >= DAC_TRIGGER_PIN_LOW)
    {
        bits = DAC_CTL_TRGEN_Msk | (DAC_SELECT_PIN << DAC_CTL_TRGSEL_Pos) |
               ((trigger - DAC_TRIGGER_PIN_LOW) << DAC_CTL_ETRGSEL_Pos);
    }
    else if (trigger == DAC_TRIGGER_SOFTWARE)
    {
        bits = DAC_CTL_TRGEN_Msk;
    }
    else
    {
        /* DAC_TRIGGER_WRITE: no trigger */
    }
    return bits;
}

SPL_Status DAC_StructInit(DAC_InitTypeDef *cfg)
{
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    cfg->bits = 12U;
    cfg->bypass = 0U;
    cfg->settleClocks = DAC_SETTLE_CLOCKS_MAX;
    cfg->trigger = DAC_TRIGGER_WRITE;
    cfg->initial = 0U;
    cfg->interrupts = 0U;
    return SPL_OK;
}

SPL_Status DAC_CalcSettleClocks(uint32_t clockHz, uint32_t microseconds, uint32_t *clocks)
{
    /* more than the time, never equal (TRM 6.45.5.2: 80 MHz, 8 us: greater than 0x280) */
    uint64_t value = (((uint64_t)clockHz * microseconds) / 1000000U) + 1U;

    SPL_REQUIRE(clocks != NULL, SPL_ERR_PARAM);
    if ((clockHz == 0U) || (microseconds == 0U) || (value > DAC_SETTLE_CLOCKS_MAX))
    {
        return SPL_ERR_PARAM; /* a wrapped field would make the time far too short */
    }
    *clocks = (uint32_t)value;
    return SPL_OK;
}

SPL_Status DAC_Init(DAC_T *dac, const DAC_InitTypeDef *cfg)
{
    uint32_t control = DAC_CTL_DACEN_Msk;

    M460_REQUIRE_OK(DAC_Check(dac));
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    if (((cfg->bits != 12U) && (cfg->bits != 8U)) || (cfg->bypass > 1U) ||
        (cfg->settleClocks == 0U) || (cfg->settleClocks > DAC_SETTLE_CLOCKS_MAX) ||
        (cfg->trigger > DAC_TRIGGER_TIMER3) || ((cfg->interrupts & ~DAC_FLAGS_CLEARABLE) != 0U))
    {
        return SPL_ERR_PARAM; /* other fields, or a truncated time */
    }
    control |= (cfg->bits == 8U) ? DAC_WIDTH_8 : 0U;
    control |= (cfg->bypass != 0U) ? DAC_CTL_BYPASS_Msk : 0U;
    if (cfg->initial > DAC_MaxCode(control))
    {
        return SPL_ERR_PARAM; /* another output voltage */
    }
    if (((dac->CTL & DAC_CTL_DACEN_Msk) != 0U) || ((DAC0->CTL & DAC_CTL_GRPEN_Msk) != 0U))
    {
        return SPL_ERR_STATE; /* in use: the output would jump */
    }
    dac->TCTL = cfg->settleClocks;
    dac->CTL = control;                /* on, without trigger: the next write goes to the output */
    dac->STATUS = DAC_FLAGS_CLEARABLE; /* write-1-to-clear, before the conversion that sets DONE */
    dac->DAT = cfg->initial;
    control |= DAC_TriggerBits(cfg->trigger);
    control |= ((cfg->interrupts & DAC_FLAG_DONE) != 0U) ? DAC_CTL_DACIEN_Msk : 0U;
    control |= ((cfg->interrupts & DAC_FLAG_UNDERRUN) != 0U) ? DAC_CTL_DMAURIEN_Msk : 0U;
    dac->CTL = control;
    if ((dac->CTL != control) || (dac->TCTL != cfg->settleClocks))
    {
        dac->CTL = 0U;
        return SPL_ERR_HW; /* configuration not taken */
    }
    return SPL_OK;
}

SPL_Status DAC_Disable(DAC_T *dac)
{
    M460_REQUIRE_OK(DAC_Check(dac));
    if (DAC_Follows(dac) != 0U)
    {
        return SPL_ERR_STATE; /* no effect: DAC1 works with the settings of DAC0 */
    }
    dac->CTL = 0U;
    return SPL_OK;
}

SPL_Status DAC_Write(DAC_T *dac, uint32_t value)
{
    uint32_t control;

    M460_REQUIRE_OK(DAC_Check(dac));
    control = dac->CTL;
    if (value > DAC_MaxCode(control))
    {
        return SPL_ERR_PARAM; /* the high bits are ignored by the chip: another voltage */
    }
    if ((control & DAC_CTL_DACEN_Msk) == 0U)
    {
        return SPL_ERR_STATE; /* no output */
    }
    dac->DAT = value;
    return SPL_OK;
}

SPL_Status DAC_Trigger(DAC_T *dac)
{
    M460_REQUIRE_OK(DAC_Check(dac));
    if (DAC_Follows(dac) != 0U)
    {
        return SPL_ERR_STATE; /* no effect: DAC1 works with the settings of DAC0 */
    }
    if ((dac->CTL & (DAC_CTL_DACEN_Msk | DAC_CTL_TRGEN_Msk | DAC_CTL_TRGSEL_Msk)) !=
        (DAC_CTL_DACEN_Msk | DAC_CTL_TRGEN_Msk))
    {
        return SPL_ERR_STATE; /* the trigger would be lost */
    }
    dac->SWTRG = DAC_SWTRG_SWTRG_Msk;
    return SPL_OK;
}

SPL_Status DAC_ReadOutput(DAC_T *dac, uint32_t *value)
{
    M460_REQUIRE_OK(DAC_Check(dac));
    SPL_REQUIRE(value != NULL, SPL_ERR_PARAM);
    *value = dac->DATOUT;
    return SPL_OK;
}

SPL_Status DAC_DmaEnable(DAC_T *dac)
{
    M460_REQUIRE_OK(DAC_Check(dac));
    if (((DAC0->CTL & DAC_CTL_GRPEN_Msk) != 0U) || ((dac->CTL & DAC_CTL_DACEN_Msk) == 0U))
    {
        return SPL_ERR_STATE; /* the group is fed by GRPDAT; off: no conversion, no request */
    }
    dac->STATUS = DAC_STATUS_DMAUDR_Msk; /* write-1-to-clear */
    dac->CTL |= DAC_CTL_DMAEN_Msk;
    return ((dac->CTL & DAC_CTL_DMAEN_Msk) != 0U) ? SPL_OK : SPL_ERR_HW;
}

SPL_Status DAC_DmaDisable(DAC_T *dac)
{
    M460_REQUIRE_OK(DAC_Check(dac));
    if (DAC_Follows(dac) != 0U)
    {
        return SPL_ERR_STATE; /* no effect: DAC1 works with the settings of DAC0 */
    }
    dac->CTL &= ~DAC_CTL_DMAEN_Msk;
    return SPL_OK;
}

SPL_Status DAC_GroupEnable(void)
{
    M460_REQUIRE_OK(DAC_Check(DAC0));
    if (((DAC0->CTL & DAC1->CTL & DAC_CTL_DACEN_Msk) == 0U) ||
        (((DAC0->CTL ^ DAC1->CTL) & DAC_CTL_BWSEL_Msk) != 0U) ||
        (((DAC0->CTL | DAC1->CTL) & DAC_CTL_DMAEN_Msk) != 0U))
    {
        return SPL_ERR_STATE; /* one output would stay behind, change its scale or follow a PDMA */
    }
    DAC0->CTL |= DAC_CTL_GRPEN_Msk;
    return ((DAC0->CTL & DAC_CTL_GRPEN_Msk) != 0U) ? SPL_OK : SPL_ERR_HW;
}

SPL_Status DAC_WritePair(uint32_t value0, uint32_t value1)
{
    uint32_t control;

    M460_REQUIRE_OK(DAC_Check(DAC0));
    control = DAC0->CTL;
    if ((value0 > DAC_MaxCode(control)) || (value1 > DAC_MaxCode(control)))
    {
        return SPL_ERR_PARAM; /* another voltage, or bits of the other converter */
    }
    if ((control & DAC_CTL_GRPEN_Msk) == 0U)
    {
        return SPL_ERR_STATE; /* the register works in group mode only */
    }
    DAC0->GRPDAT = value0 | (value1 << DAC_GRPDAT_DAC1DAT_Pos);
    return SPL_OK;
}

SPL_Status DAC_ReadFlags(DAC_T *dac, uint32_t *flags)
{
    M460_REQUIRE_OK(DAC_Check(dac));
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    *flags = dac->STATUS & (DAC_FLAGS_CLEARABLE | DAC_FLAG_BUSY);
    return SPL_OK;
}

SPL_Status DAC_ClearFlags(DAC_T *dac, uint32_t flags)
{
    M460_REQUIRE_OK(DAC_Check(dac));
    if (((flags & DAC_FLAGS_CLEARABLE) == 0U) ||
        ((flags & ~(DAC_FLAGS_CLEARABLE | DAC_FLAG_BUSY)) != 0U))
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    dac->STATUS = flags & DAC_FLAGS_CLEARABLE; /* write-1-to-clear */
    (void)dac->STATUS;                         /* the write has arrived when the handler returns */
    return SPL_OK;
}
