/* BPWM generator and capture driver, see Inc/m460_bpwm.h and Docs/v0.1_BPWM_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_bpwm.h"
#include "m460_priv.h"

#define BPWM_CHANNELS_ALL 0x3FU
/* Waveform events, 2 bits per channel, all six channels: 1 low, 2 high. */
#define BPWM_WGCTL0_ZERO_HIGH 0x00000AAAU
#define BPWM_WGCTL1_UP_LOW 0x00000555U
#define BPWM_WGCTL1_DOWN_HIGH 0x0AAA0000U
#define BPWM_CAPTURE_TOP 0xFFFFU
/* Debug bits of CTL0 belong to the debugger. */
#define BPWM_CTL0_DEBUG (BPWM_CTL0_DBGHALT_Msk | BPWM_CTL0_DBGTRIOFF_Msk)

M460_STATIC_ASSERT(BPWM_EVENT_PERIOD == BPWM_INTEN_PIEN0_Msk, bpwm_event_period);
M460_STATIC_ASSERT(BPWM_EVENT_COMPARE_DOWN(5U) == BPWM_INTEN_CMPDIEN5_Msk, bpwm_event_down);
M460_STATIC_ASSERT(BPWM_CAPTURE_FALLING(5U) == BPWM_CAPIF_CAPFIF5_Msk, bpwm_capture_falling);

/* SPL_OK; PARAM: not a BPWM instance; STATE: its module clock is off. */
static SPL_Status BPWM_Check(const BPWM_T *bpwm)
{
    uint32_t clock;

    if (bpwm == BPWM0)
    {
        clock = CLK_APBCLK1_BPWM0CKEN_Msk;
    }
    else if (bpwm == BPWM1)
    {
        clock = CLK_APBCLK1_BPWM1CKEN_Msk;
    }
    else
    {
        return SPL_ERR_PARAM;
    }
    return ((CLK->APBCLK1 & clock) != 0U) ? SPL_OK : SPL_ERR_STATE;
}

/* A mask of one or more existing channels. */
static uint32_t BPWM_ChannelsValid(uint32_t channels)
{
    return ((channels != 0U) && ((channels & ~BPWM_CHANNELS_ALL) == 0U)) ? 1U : 0U;
}

/* Period in counts as configured: the register holds one less in edge alignment. */
static uint32_t BPWM_PeriodCounts(const BPWM_T *bpwm)
{
    uint32_t period = bpwm->PERIOD;

    return ((bpwm->CTL1 & BPWM_CTL1_CNTTYPE0_Msk) == 0U) ? (period + 1U) : period;
}

/* A module is configured when PERIOD is not 0: the reset value is 0, a failed configuration puts it
 * back to 0, no configuration writes 0. */

/* Stopped module: everything that could act during the new configuration off. */
static void BPWM_Quiet(BPWM_T *bpwm)
{
    bpwm->INTEN = 0U;
    bpwm->CAPIEN = 0U;
    bpwm->CAPINEN = 0U;
    bpwm->CAPCTL = 0U;
    bpwm->SSCTL = 0U;
    bpwm->EADCTS0 = 0U;
    bpwm->EADCTS1 = 0U;
    bpwm->CTL0 &= BPWM_CTL0_DEBUG;          /* period loading mode */
    bpwm->CNTCLR = BPWM_CNTCLR_CNTCLR0_Msk; /* clears itself */
}

/* After a configuration that was not taken: nothing can start the counter, no event comes. */
static void BPWM_Reject(BPWM_T *bpwm)
{
    BPWM_Quiet(bpwm);
    bpwm->PERIOD = 0U;
}

/* 1: configured by BPWM_Init, not by BPWM_CaptureInit. */
static uint32_t BPWM_IsGenerator(const BPWM_T *bpwm)
{
    return ((bpwm->PERIOD != 0U) && (bpwm->CAPINEN == 0U)) ? 1U : 0U;
}

static void BPWM_ClearAllFlags(BPWM_T *bpwm)
{
    bpwm->INTSTS = BPWM_EVENTS_ALL; /* write-1-to-clear */
    bpwm->CAPIF = BPWM_CAPTURE_ALL; /* write-1-to-clear */
}

SPL_Status BPWM_StructInit(BPWM_InitTypeDef *cfg)
{
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    cfg->align = BPWM_ALIGN_EDGE;
    cfg->prescale = 1U;
    cfg->period = 1000U;
    return SPL_OK;
}

SPL_Status BPWM_Init(BPWM_T *bpwm, const BPWM_InitTypeDef *cfg)
{
    uint32_t top;
    uint32_t compare = BPWM_WGCTL1_UP_LOW;
    uint32_t n;

    M460_REQUIRE_OK(BPWM_Check(bpwm));
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    if (((cfg->align != BPWM_ALIGN_EDGE) && (cfg->align != BPWM_ALIGN_CENTER)) ||
        (cfg->prescale == 0U) || (cfg->prescale > BPWM_PRESCALE_MAX) || (cfg->period < 2U) ||
        (cfg->period > BPWM_PERIOD_MAX))
    {
        return SPL_ERR_PARAM; /* a truncated value, or another waveform */
    }
    if ((bpwm->CNTEN & BPWM_CNTEN_CNTEN0_Msk) != 0U)
    {
        return SPL_ERR_STATE; /* running: every channel would change in the middle of a period */
    }
    top = (cfg->align == BPWM_ALIGN_EDGE) ? (cfg->period - 1U) : cfg->period;
    if (cfg->align == BPWM_ALIGN_CENTER)
    {
        compare |= BPWM_WGCTL1_DOWN_HIGH;
    }
    BPWM_Quiet(bpwm);
    bpwm->CTL1 = cfg->align;
    bpwm->CLKPSC = cfg->prescale - 1U;
    bpwm->PERIOD = top;
    for (n = 0U; n < BPWM_CHANNEL_COUNT; n++)
    {
        bpwm->CMPDAT[n] = 0U;
    }
    bpwm->WGCTL0 = BPWM_WGCTL0_ZERO_HIGH;
    bpwm->WGCTL1 = compare;
    BPWM_ClearAllFlags(bpwm);
    if ((bpwm->CTL1 != cfg->align) || (bpwm->CLKPSC != (cfg->prescale - 1U)) ||
        (bpwm->PERIOD != top) || (bpwm->WGCTL0 != BPWM_WGCTL0_ZERO_HIGH) ||
        (bpwm->WGCTL1 != compare))
    {
        BPWM_Reject(bpwm);
        bpwm->POEN = 0U;   /* a generator that is not configured must not drive the pins */
        return SPL_ERR_HW; /* configuration not taken */
    }
    return SPL_OK;
}

SPL_Status BPWM_SetInversion(BPWM_T *bpwm, uint32_t channels)
{
    M460_REQUIRE_OK(BPWM_Check(bpwm));
    if ((channels & ~BPWM_CHANNELS_ALL) != 0U)
    {
        return SPL_ERR_PARAM; /* reserved bits */
    }
    if (((bpwm->CNTEN & BPWM_CNTEN_CNTEN0_Msk) != 0U) || (bpwm->PERIOD == 0U))
    {
        return SPL_ERR_STATE; /* a running output would jump, or no good configuration */
    }
    bpwm->POLCTL = channels;
    return SPL_OK;
}

SPL_Status BPWM_SetDuty(BPWM_T *bpwm, uint32_t channel, uint32_t duty)
{
    M460_REQUIRE_OK(BPWM_Check(bpwm));
    if (channel >= BPWM_CHANNEL_COUNT)
    {
        return SPL_ERR_PARAM; /* another register */
    }
    if (BPWM_IsGenerator(bpwm) == 0U)
    {
        return SPL_ERR_STATE; /* no generator here */
    }
    if ((duty > BPWM_PeriodCounts(bpwm)) || (duty > BPWM_PERIOD_MAX))
    {
        return SPL_ERR_PARAM; /* more than 100 %, or truncated */
    }
    bpwm->CMPDAT[channel] = duty;
    return SPL_OK;
}

SPL_Status BPWM_SetPeriod(BPWM_T *bpwm, uint32_t period)
{
    uint32_t n;

    M460_REQUIRE_OK(BPWM_Check(bpwm));
    if ((period < 2U) || (period > BPWM_PERIOD_MAX))
    {
        return SPL_ERR_PARAM; /* truncated */
    }
    if (BPWM_IsGenerator(bpwm) == 0U)
    {
        return SPL_ERR_STATE; /* no generator here */
    }
    for (n = 0U; n < BPWM_CHANNEL_COUNT; n++)
    {
        if (bpwm->CMPDAT[n] > period)
        {
            return SPL_ERR_PARAM; /* this channel would go to 100 % */
        }
    }
    bpwm->PERIOD = ((bpwm->CTL1 & BPWM_CTL1_CNTTYPE0_Msk) == 0U) ? (period - 1U) : period;
    return SPL_OK;
}

SPL_Status BPWM_EnableOutputs(BPWM_T *bpwm, uint32_t channels)
{
    M460_REQUIRE_OK(BPWM_Check(bpwm));
    if (BPWM_ChannelsValid(channels) == 0U)
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    if (bpwm->PERIOD == 0U)
    {
        return SPL_ERR_STATE; /* never configured, or the configuration failed */
    }
    bpwm->POEN |= channels;
    return SPL_OK;
}

SPL_Status BPWM_DisableOutputs(BPWM_T *bpwm, uint32_t channels)
{
    M460_REQUIRE_OK(BPWM_Check(bpwm));
    if (BPWM_ChannelsValid(channels) == 0U)
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    bpwm->POEN &= ~channels;
    return SPL_OK;
}

SPL_Status BPWM_ForceLevels(BPWM_T *bpwm, uint32_t channels, uint32_t levels)
{
    M460_REQUIRE_OK(BPWM_Check(bpwm));
    if (BPWM_ChannelsValid(channels) == 0U)
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    if ((levels & ~channels) != 0U)
    {
        return SPL_ERR_PARAM; /* the level of another channel would change */
    }
    bpwm->MSK = (bpwm->MSK & ~channels) | levels; /* level first, then the switch to it */
    bpwm->MSKEN |= channels;
    return SPL_OK;
}

SPL_Status BPWM_ReleaseLevels(BPWM_T *bpwm, uint32_t channels)
{
    M460_REQUIRE_OK(BPWM_Check(bpwm));
    if (BPWM_ChannelsValid(channels) == 0U)
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    bpwm->MSKEN &= ~channels;
    return SPL_OK;
}

SPL_Status BPWM_StartCounter(BPWM_T *bpwm)
{
    M460_REQUIRE_OK(BPWM_Check(bpwm));
    if (bpwm->PERIOD == 0U)
    {
        return SPL_ERR_STATE; /* never configured, or the configuration failed */
    }
    bpwm->CNTEN = BPWM_CNTEN_CNTEN0_Msk;
    return SPL_OK;
}

SPL_Status BPWM_StopCounter(BPWM_T *bpwm)
{
    M460_REQUIRE_OK(BPWM_Check(bpwm));
    bpwm->CNTEN = 0U;
    return SPL_OK;
}

SPL_Status BPWM_ConfigSyncStart(BPWM_T *bpwm, uint32_t source)
{
    M460_REQUIRE_OK(BPWM_Check(bpwm));
    if (source > BPWM_SYNC_FROM_BPWM1)
    {
        return SPL_ERR_PARAM; /* reserved bits */
    }
    if ((source != BPWM_SYNC_OFF) && (bpwm->PERIOD == 0U))
    {
        return SPL_ERR_STATE; /* never configured, or the configuration failed */
    }
    bpwm->SSCTL = (source == BPWM_SYNC_OFF)
                      ? 0U
                      : (((source - 1U) << BPWM_SSCTL_SSRC_Pos) | BPWM_SSCTL_SSEN0_Msk);
    return SPL_OK;
}

SPL_Status BPWM_TriggerSyncStart(BPWM_T *bpwm)
{
    M460_REQUIRE_OK(BPWM_Check(bpwm));
    bpwm->SSTRG = BPWM_SSTRG_CNTSEN_Msk;
    return SPL_OK;
}

SPL_Status BPWM_SetAdcTrigger(BPWM_T *bpwm, uint32_t channel, uint32_t trigger)
{
    uint32_t field = 0U;

    M460_REQUIRE_OK(BPWM_Check(bpwm));
    if ((channel >= BPWM_CHANNEL_COUNT) || (trigger > BPWM_ADC_TRIGGER_COMPARE_DOWN))
    {
        return SPL_ERR_PARAM; /* the trigger of another channel */
    }
    if (trigger != BPWM_ADC_TRIGGER_OFF)
    {
        if (bpwm->PERIOD == 0U)
        {
            return SPL_ERR_STATE; /* never configured, or the configuration failed */
        }
        field = BPWM_EADCTS0_TRGEN0_Msk | (trigger - 1U);
        if ((trigger >= BPWM_ADC_TRIGGER_COMPARE_UP) && ((channel & 1U) != 0U))
        {
            field += 5U; /* compare events of the odd channel: codes 8 and 9 */
        }
    }
    if (channel < 4U)
    {
        bpwm->EADCTS0 = (bpwm->EADCTS0 & ~(0xFFU << (channel * 8U))) | (field << (channel * 8U));
    }
    else
    {
        bpwm->EADCTS1 =
            (bpwm->EADCTS1 & ~(0xFFU << ((channel - 4U) * 8U))) | (field << ((channel - 4U) * 8U));
    }
    return SPL_OK;
}

SPL_Status BPWM_EnableInterrupts(BPWM_T *bpwm, uint32_t events)
{
    M460_REQUIRE_OK(BPWM_Check(bpwm));
    if ((events == 0U) || ((events & ~BPWM_EVENTS_ALL) != 0U))
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    if (bpwm->PERIOD == 0U)
    {
        return SPL_ERR_STATE; /* never configured, or the configuration failed */
    }
    bpwm->INTEN |= events;
    return SPL_OK;
}

SPL_Status BPWM_DisableInterrupts(BPWM_T *bpwm, uint32_t events)
{
    M460_REQUIRE_OK(BPWM_Check(bpwm));
    if ((events == 0U) || ((events & ~BPWM_EVENTS_ALL) != 0U))
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    bpwm->INTEN &= ~events;
    return SPL_OK;
}

SPL_Status BPWM_ReadFlags(BPWM_T *bpwm, uint32_t *events)
{
    M460_REQUIRE_OK(BPWM_Check(bpwm));
    SPL_REQUIRE(events != NULL, SPL_ERR_PARAM);
    *events = bpwm->INTSTS & BPWM_EVENTS_ALL;
    return SPL_OK;
}

SPL_Status BPWM_ClearFlags(BPWM_T *bpwm, uint32_t events)
{
    M460_REQUIRE_OK(BPWM_Check(bpwm));
    if ((events == 0U) || ((events & ~BPWM_EVENTS_ALL) != 0U))
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    bpwm->INTSTS = events; /* write-1-to-clear: direct write */
    (void)bpwm->INTSTS;    /* read-back: the clear has reached the register (METHOD 1.7) */
    return SPL_OK;
}

SPL_Status BPWM_CaptureInit(BPWM_T *bpwm, uint32_t channels, uint32_t prescale)
{
    M460_REQUIRE_OK(BPWM_Check(bpwm));
    if ((channels == 0U) || ((channels & ~BPWM_CHANNELS_ALL) != 0U) || (prescale == 0U) ||
        (prescale > BPWM_PRESCALE_MAX))
    {
        return SPL_ERR_PARAM; /* other fields, or a wrapped divider */
    }
    if ((bpwm->CNTEN & BPWM_CNTEN_CNTEN0_Msk) != 0U)
    {
        return SPL_ERR_STATE; /* the generator or a measurement uses the counter */
    }
    BPWM_Quiet(bpwm);
    bpwm->CTL1 = BPWM_ALIGN_EDGE;
    bpwm->CLKPSC = prescale - 1U;
    bpwm->PERIOD = BPWM_CAPTURE_TOP;
    bpwm->CAPCTL = channels; /* CAPENn */
    bpwm->CAPINEN = channels;
    BPWM_ClearAllFlags(bpwm);
    if ((bpwm->CTL1 != BPWM_ALIGN_EDGE) || (bpwm->CLKPSC != (prescale - 1U)) ||
        (bpwm->PERIOD != BPWM_CAPTURE_TOP) || (bpwm->CAPCTL != channels) ||
        (bpwm->CAPINEN != channels))
    {
        BPWM_Reject(bpwm);
        return SPL_ERR_HW; /* configuration not taken */
    }
    return SPL_OK;
}

SPL_Status BPWM_ReadCapture(BPWM_T *bpwm, uint32_t channel, uint32_t *rising, uint32_t *falling)
{
    M460_REQUIRE_OK(BPWM_Check(bpwm));
    SPL_REQUIRE((rising != NULL) && (falling != NULL), SPL_ERR_PARAM);
    if (channel >= BPWM_CHANNEL_COUNT)
    {
        return SPL_ERR_PARAM; /* another register */
    }
    *rising = bpwm->CAPDAT[channel].RCAPDAT;
    *falling = bpwm->CAPDAT[channel].FCAPDAT;
    return SPL_OK;
}

SPL_Status BPWM_SetCaptureInterrupts(BPWM_T *bpwm, uint32_t captures)
{
    M460_REQUIRE_OK(BPWM_Check(bpwm));
    if ((captures & ~BPWM_CAPTURE_ALL) != 0U)
    {
        return SPL_ERR_PARAM; /* reserved bits */
    }
    if (((captures | (captures >> 8)) & BPWM_CHANNELS_ALL & ~bpwm->CAPINEN) != 0U)
    {
        return SPL_ERR_STATE; /* this edge is never seen */
    }
    bpwm->CAPIEN = captures;
    return SPL_OK;
}

SPL_Status BPWM_ReadCaptureFlags(BPWM_T *bpwm, uint32_t *captures, uint32_t *lost)
{
    M460_REQUIRE_OK(BPWM_Check(bpwm));
    SPL_REQUIRE((captures != NULL) && (lost != NULL), SPL_ERR_PARAM);
    *lost = bpwm->CAPSTS & BPWM_CAPTURE_ALL; /* before the flags: an edge in between is not lost */
    *captures = bpwm->CAPIF & BPWM_CAPTURE_ALL;
    return SPL_OK;
}

SPL_Status BPWM_ClearCaptureFlags(BPWM_T *bpwm, uint32_t captures)
{
    M460_REQUIRE_OK(BPWM_Check(bpwm));
    if ((captures == 0U) || ((captures & ~BPWM_CAPTURE_ALL) != 0U))
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    bpwm->CAPIF = captures; /* write-1-to-clear: direct write */
    (void)bpwm->CAPIF;      /* read-back: the clear has reached the register (METHOD 1.7) */
    return SPL_OK;
}
