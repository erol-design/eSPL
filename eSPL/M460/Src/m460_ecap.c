/* Input capture timer driver, see Inc/m460_ecap.h and Docs/v0.1_ECAP_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_ecap.h"
#include "m460_priv.h"

#define ECAP_DIVIDER_CODES 8U
#define ECAP_CTL0_RUN (ECAP_CTL0_CAPEN_Msk | ECAP_CTL0_CNTEN_Msk)

/* Control register after a failed ECAP_Init: restart at compare without compare, which ECAP_Init
 * refuses; the module does nothing with it. */
#define ECAP_CONTROL_FAILED ((uint32_t)ECAP_CTL0_CMPCLREN_Msk)

/* The interrupt enables follow the flags only for the captures: overflow and compare are swapped.
 */
#define ECAP_CAPTURE_FLAGS 7U
M460_STATIC_ASSERT(ECAP_FLAG_COMPARE == ECAP_STATUS_CAPCMPF_Msk, ecap_flag_compare);
M460_STATIC_ASSERT(ECAP_FLAG_OVERFLOW == ECAP_STATUS_CAPOVF_Msk, ecap_flag_overflow);

/* SPL_OK; PARAM: not an ECAP instance; STATE: its module clock is off. */
static SPL_Status ECAP_Check(const ECAP_T *ecap)
{
    uint32_t clock;

    if (ecap == ECAP0)
    {
        clock = CLK_APBCLK1_ECAP0CKEN_Msk;
    }
    else if (ecap == ECAP1)
    {
        clock = CLK_APBCLK1_ECAP1CKEN_Msk;
    }
    else if (ecap == ECAP2)
    {
        clock = CLK_APBCLK1_ECAP2CKEN_Msk;
    }
    else if (ecap == ECAP3)
    {
        clock = CLK_APBCLK1_ECAP3CKEN_Msk;
    }
    else
    {
        return SPL_ERR_PARAM;
    }
    return ((CLK->APBCLK1 & clock) != 0U) ? SPL_OK : SPL_ERR_STATE;
}

/* Register code of a counter divider; ECAP_DIVIDER_CODES: not possible. */
static uint32_t ECAP_DividerCode(uint32_t divider)
{
    static const uint8_t dividers[ECAP_DIVIDER_CODES] = {1U, 4U, 16U, 32U, 64U, 96U, 112U, 128U};
    uint32_t code = 0U;

    while ((code < ECAP_DIVIDER_CODES) && (dividers[code] != divider))
    {
        code++;
    }
    return code;
}

static uint32_t ECAP_ConfigValid(const ECAP_T *ecap, const ECAP_InitTypeDef *cfg)
{
    uint32_t n;

    if ((ECAP_DividerCode(cfg->divider) == ECAP_DIVIDER_CODES) ||
        ((cfg->filter > ECAP_FILTER_DIV64) && (cfg->filter != ECAP_FILTER_OFF)) ||
        (cfg->compare > ECAP_COUNT_MAX) || (cfg->compareRestart > 1U) ||
        ((cfg->compareRestart == 1U) && (cfg->compare == 0U)) ||
        ((cfg->interrupts & ~ECAP_FLAGS_ALL) != 0U) ||
        (((cfg->interrupts & ECAP_FLAG_COMPARE) != 0U) && (cfg->compare == 0U)))
    {
        return 0U;
    }
    for (n = 0U; n < ECAP_CHANNEL_COUNT; n++)
    {
        const ECAP_ChannelTypeDef *channel = &cfg->channel[n];

        if ((channel->enabled > 1U) ||
            ((channel->enabled == 0U) && ((cfg->interrupts & ECAP_FLAG_CAPTURE(n)) != 0U)))
        {
            return 0U; /* not 0 or 1, or an interrupt that would never come */
        }
        if ((channel->enabled == 1U) &&
            ((channel->source > ECAP_SOURCE_EQEI) || (channel->edge > ECAP_EDGE_BOTH) ||
             (channel->restart > 1U) || ((channel->source == ECAP_SOURCE_ACMP) && (n == 2U)) ||
             ((channel->source == ECAP_SOURCE_EQEI) && (ecap != ECAP0) && (ecap != ECAP1))))
        {
            return 0U; /* this input does not exist: the channel would never capture */
        }
    }
    return 1U;
}

SPL_Status ECAP_StructInit(ECAP_InitTypeDef *cfg)
{
    uint32_t n;

    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    cfg->divider = 1U;
    cfg->filter = ECAP_FILTER_DIV1;
    cfg->compare = 0U;
    cfg->compareRestart = 0U;
    for (n = 0U; n < ECAP_CHANNEL_COUNT; n++)
    {
        cfg->channel[n].enabled = 0U;
        cfg->channel[n].source = ECAP_SOURCE_PIN;
        cfg->channel[n].edge = ECAP_EDGE_RISING;
        cfg->channel[n].restart = 0U;
    }
    cfg->interrupts = 0U;
    return SPL_OK;
}

SPL_Status ECAP_Init(ECAP_T *ecap, const ECAP_InitTypeDef *cfg)
{
    uint32_t control0;
    uint32_t control1;
    uint32_t n;

    M460_REQUIRE_OK(ECAP_Check(ecap));
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    if (ECAP_ConfigValid(ecap, cfg) == 0U)
    {
        return SPL_ERR_PARAM; /* other fields, or a channel without an input */
    }
    if ((ecap->CTL0 & ECAP_CTL0_RUN) != 0U)
    {
        return SPL_ERR_STATE; /* running: filter and source changes make false edges */
    }
    control0 = cfg->filter | ((cfg->interrupts & ECAP_CAPTURE_FLAGS) << ECAP_CTL0_CAPIEN0_Pos);
    control0 |= ((cfg->interrupts & ECAP_FLAG_OVERFLOW) != 0U) ? ECAP_CTL0_OVIEN_Msk : 0U;
    control0 |= ((cfg->interrupts & ECAP_FLAG_COMPARE) != 0U) ? ECAP_CTL0_CMPIEN_Msk : 0U;
    control0 |= (cfg->compare != 0U) ? ECAP_CTL0_CMPEN_Msk : 0U;
    control0 |= (cfg->compareRestart != 0U) ? ECAP_CTL0_CMPCLREN_Msk : 0U;
    control1 = ECAP_DividerCode(cfg->divider) << ECAP_CTL1_CLKSEL_Pos;
    for (n = 0U; n < ECAP_CHANNEL_COUNT; n++)
    {
        if (cfg->channel[n].enabled != 0U)
        {
            control0 |= ECAP_CTL0_IC0EN_Msk << n;
            control0 |= cfg->channel[n].source << (ECAP_CTL0_CAPSEL0_Pos + (2U * n));
            control1 |= cfg->channel[n].edge << (2U * n);
            control1 |= cfg->channel[n].restart << (ECAP_CTL1_CAP0CLREN_Pos + n);
        }
    }
    ecap->CTL0 = 0U; /* inputs and interrupts off during the change */
    ecap->CTL1 = control1;
    ecap->CNTCMP = cfg->compare;
    ecap->CNT = 0U;
    ecap->STATUS = ECAP_FLAGS_ALL; /* write-1-to-clear */
    ecap->CTL0 = control0;
    if ((ecap->CTL0 != control0) || (ecap->CTL1 != control1) || (ecap->CNTCMP != cfg->compare) ||
        (ecap->CNT != 0U))
    {
        ecap->CTL0 = ECAP_CONTROL_FAILED; /* inputs and interrupts off; ECAP_Enable: STATE */
        return SPL_ERR_HW;                /* configuration not taken */
    }
    return SPL_OK;
}

SPL_Status ECAP_Enable(ECAP_T *ecap)
{
    M460_REQUIRE_OK(ECAP_Check(ecap));
    if ((ecap->CTL0 & (ECAP_CTL0_CMPEN_Msk | ECAP_CTL0_CMPCLREN_Msk)) == ECAP_CONTROL_FAILED)
    {
        return SPL_ERR_STATE; /* the last ECAP_Init failed */
    }
    ecap->CTL0 |= ECAP_CTL0_RUN;
    return SPL_OK;
}

SPL_Status ECAP_Disable(ECAP_T *ecap)
{
    M460_REQUIRE_OK(ECAP_Check(ecap));
    ecap->CTL0 &= ~ECAP_CTL0_RUN;
    return SPL_OK;
}

SPL_Status ECAP_ReadCapture(ECAP_T *ecap, uint32_t channel, uint32_t *value)
{
    M460_REQUIRE_OK(ECAP_Check(ecap));
    SPL_REQUIRE(value != NULL, SPL_ERR_PARAM);
    if (channel == 0U)
    {
        *value = ecap->HLD0;
    }
    else if (channel == 1U)
    {
        *value = ecap->HLD1;
    }
    else if (channel == 2U)
    {
        *value = ecap->HLD2;
    }
    else
    {
        return SPL_ERR_PARAM; /* the register after the last one is the compare value */
    }
    return SPL_OK;
}

SPL_Status ECAP_GetCount(ECAP_T *ecap, uint32_t *count)
{
    M460_REQUIRE_OK(ECAP_Check(ecap));
    SPL_REQUIRE(count != NULL, SPL_ERR_PARAM);
    *count = ecap->CNT;
    return SPL_OK;
}

SPL_Status ECAP_ReadLevels(ECAP_T *ecap, uint32_t *levels)
{
    M460_REQUIRE_OK(ECAP_Check(ecap));
    SPL_REQUIRE(levels != NULL, SPL_ERR_PARAM);
    *levels = (ecap->STATUS >> ECAP_STATUS_CAP0_Pos) & 7U;
    return SPL_OK;
}

SPL_Status ECAP_ReadFlags(ECAP_T *ecap, uint32_t *flags)
{
    M460_REQUIRE_OK(ECAP_Check(ecap));
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    *flags = ecap->STATUS & ECAP_FLAGS_ALL;
    return SPL_OK;
}

SPL_Status ECAP_ClearFlags(ECAP_T *ecap, uint32_t flags)
{
    M460_REQUIRE_OK(ECAP_Check(ecap));
    if ((flags == 0U) || ((flags & ~ECAP_FLAGS_ALL) != 0U))
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    ecap->STATUS = flags; /* write-1-to-clear */
    (void)ecap->STATUS;   /* the write has arrived when the handler returns */
    return SPL_OK;
}
