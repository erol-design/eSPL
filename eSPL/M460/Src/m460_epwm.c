/* EPWM generator and capture driver, see Inc/m460_epwm.h and Docs/v0.1_EPWM_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_epwm.h"
#include "m460_priv.h"

#define EPWM_CHANNELS_ALL 0x3FU
/* Bits of channel 0 in the registers that hold one bit per event and channel. */
#define EPWM_EVENTS_OF_CHANNEL 0x01010101U   /* INTEN0, INTSTS0 */
#define EPWM_EDGES_OF_CHANNEL 0x0101U        /* CAPIEN, CAPIF */
#define EPWM_LOADMODE_OF_CHANNEL 0x00010101U /* CTL0: center, window, immediate loading */
#define EPWM_CAPCTL_OF_CHANNEL 0x01010101U   /* CAPEN, CAPINV, RCRLDEN, FCRLDEN */
#define EPWM_CNTMODE_OF_CHANNEL EPWM_CTL1_CNTMODE0_Msk
/* Waveform events, 2 bits per channel: 1 low, 2 high. */
#define EPWM_WGCTL0_OF_CHANNEL 0x00030003U
#define EPWM_WGCTL1_OF_CHANNEL 0x00030003U
#define EPWM_WGCTL0_ZERO_HIGH 0x00000002U
#define EPWM_WGCTL1_UP_LOW 0x00000001U
#define EPWM_WGCTL1_DOWN_HIGH 0x00020000U
#define EPWM_CAPTURE_TOP 0xFFFFU
/* Both brake flags of both channels of pair 0. */
#define EPWM_BRAKE_FLAGS_OF_PAIR 0x0303U
#define EPWM_INTEN1_OF_PAIR 0x0101U
#define EPWM_DTCTL_OF_PAIR (EPWM_DTCTL_RDTEN0_Msk | EPWM_DTCTL_FDTEN0_Msk | EPWM_DTCTL_DTCKSEL0_Msk)

M460_STATIC_ASSERT(EPWM_BRAKE_PIN1_LATCHED == EPWM_BRKCTL0_1_BRKP1EEN_Msk, epwm_brake_latched);
M460_STATIC_ASSERT(EPWM_BRAKE_PIN1_FOLLOW == EPWM_BRKCTL0_1_BRKP1LEN_Msk, epwm_brake_follow);
M460_STATIC_ASSERT(EPWM_EVENT_COMPARE_DOWN(5U) == EPWM_INTEN0_CMPDIEN5_Msk, epwm_event_down);
M460_STATIC_ASSERT(EPWM_CAPTURE_FALLING(5U) == EPWM_CAPIF_CFLIF5_Msk, epwm_capture_falling);

/* SPL_OK; PARAM: not an EPWM instance; STATE: its module clock is off. */
static SPL_Status EPWM_Check(const EPWM_T *epwm)
{
    uint32_t clock;

    if (epwm == EPWM0)
    {
        clock = CLK_APBCLK1_EPWM0CKEN_Msk;
    }
    else if (epwm == EPWM1)
    {
        clock = CLK_APBCLK1_EPWM1CKEN_Msk;
    }
    else
    {
        return SPL_ERR_PARAM;
    }
    return ((CLK->APBCLK1 & clock) != 0U) ? SPL_OK : SPL_ERR_STATE;
}

/* A mask of one or more existing channels. */
static uint32_t EPWM_ChannelsValid(uint32_t channels)
{
    return ((channels != 0U) && ((channels & ~EPWM_CHANNELS_ALL) == 0U)) ? 1U : 0U;
}

/* Odd channels of the complementary pairs. Their counter, period and prescaler are not used; their
 * comparator and waveform events are a second set of the even channel (TRM 6.12.5.8). */
static uint32_t EPWM_Followers(const EPWM_T *epwm)
{
    uint32_t pairs = epwm->CTL1 >> EPWM_CTL1_OUTMODE0_Pos;

    return ((pairs & 1U) << 1) | ((pairs & 2U) << 2) | ((pairs & 4U) << 3);
}

static uint32_t EPWM_IsFollower(const EPWM_T *epwm, uint32_t channel)
{
    return (EPWM_Followers(epwm) >> channel) & 1U;
}

/* 1: the counter of every channel in the mask is configured, for the odd channel of a complementary
 * pair that of the even one. The reset value of PERIOD is 0, a failed Init puts it back to 0, no
 * configuration writes 0. */
static uint32_t EPWM_Configured(const EPWM_T *epwm, uint32_t channels)
{
    uint32_t followers = channels & EPWM_Followers(epwm);
    uint32_t counting = (channels & ~followers) | (followers >> 1);
    uint32_t n;

    for (n = 0U; n < EPWM_CHANNEL_COUNT; n++)
    {
        if (((counting & (1U << n)) != 0U) && (epwm->PERIOD[n] == 0U))
        {
            return 0U;
        }
    }
    return 1U;
}

/* 1: configured by EPWM_ChannelInit, not by EPWM_CaptureInit. */
static uint32_t EPWM_IsGenerator(const EPWM_T *epwm, uint32_t channel)
{
    return ((epwm->PERIOD[channel] != 0U) && ((epwm->CAPINEN & (1U << channel)) == 0U)) ? 1U : 0U;
}

/* Stopped channel: every function that could act during the new configuration off, flags and count
 * cleared. The load mode is the period loading mode. */
static void EPWM_ChannelReset(EPWM_T *epwm, uint32_t channel)
{
    epwm->INTEN0 &= ~(EPWM_EVENTS_OF_CHANNEL << channel);
    epwm->CAPIEN &= ~(EPWM_EDGES_OF_CHANNEL << channel);
    epwm->CAPINEN &= ~(1U << channel);
    epwm->CAPCTL &= ~(EPWM_CAPCTL_OF_CHANNEL << channel);
    epwm->SSCTL &= ~(1U << channel);
    if (channel < 4U)
    {
        epwm->EADCTS0 &= ~(0xFFU << (channel * 8U));
    }
    else
    {
        epwm->EADCTS1 &= ~(0xFFU << ((channel - 4U) * 8U));
    }
    epwm->CTL0 &= ~(EPWM_LOADMODE_OF_CHANNEL << channel);
    epwm->CNTCLR = 1U << channel; /* clears itself */
}

/* After a configuration that was not taken: nothing can start the channel, no event comes from it.
 */
static void EPWM_ChannelReject(EPWM_T *epwm, uint32_t channel)
{
    EPWM_ChannelReset(epwm, channel);
    epwm->PERIOD[channel] = 0U;
}

static void EPWM_ClearChannelFlags(EPWM_T *epwm, uint32_t channel)
{
    epwm->INTSTS0 = EPWM_EVENTS_OF_CHANNEL << channel; /* write-1-to-clear */
    epwm->CAPIF = EPWM_EDGES_OF_CHANNEL << channel;    /* write-1-to-clear */
}

SPL_Status EPWM_StructInit(EPWM_ChannelTypeDef *cfg)
{
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    cfg->align = EPWM_ALIGN_EDGE;
    cfg->prescale = 1U;
    cfg->period = 1000U;
    cfg->duty = 0U;
    cfg->inverted = 0U;
    return SPL_OK;
}

SPL_Status EPWM_ChannelInit(EPWM_T *epwm, uint32_t channel, const EPWM_ChannelTypeDef *cfg)
{
    uint32_t top;
    uint32_t type;
    uint32_t typeMask;
    uint32_t zero;
    uint32_t compare;
    uint32_t pins;

    M460_REQUIRE_OK(EPWM_Check(epwm));
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    if ((channel >= EPWM_CHANNEL_COUNT) ||
        ((cfg->align != EPWM_ALIGN_EDGE) && (cfg->align != EPWM_ALIGN_CENTER)) ||
        (cfg->prescale == 0U) || (cfg->prescale > EPWM_PRESCALE_MAX) || (cfg->period < 2U) ||
        (cfg->period > EPWM_PERIOD_MAX) || (cfg->duty > cfg->period) || (cfg->inverted > 1U))
    {
        return SPL_ERR_PARAM; /* other fields, a truncated value, or another waveform */
    }
    if ((epwm->CNTEN & (1U << channel)) != 0U)
    {
        return SPL_ERR_STATE; /* running: the waveform would change in the middle of a period */
    }
    if (EPWM_IsFollower(epwm, channel) != 0U)
    {
        return SPL_ERR_STATE; /* its own counter is not used: the even channel makes both pins */
    }
    top = (cfg->align == EPWM_ALIGN_EDGE) ? (cfg->period - 1U) : cfg->period;
    typeMask = ((uint32_t)EPWM_CTL1_CNTTYPE0_Msk << (channel * 2U)) |
               ((uint32_t)EPWM_CNTMODE_OF_CHANNEL << channel);
    type = cfg->align << (channel * 2U);
    zero = EPWM_WGCTL0_ZERO_HIGH << (channel * 2U);
    compare = EPWM_WGCTL1_UP_LOW;
    if (cfg->align == EPWM_ALIGN_CENTER)
    {
        compare |= EPWM_WGCTL1_DOWN_HIGH;
    }
    compare <<= channel * 2U;
    /* both pins of a complementary pair: with different inversions they are on together (HW-068) */
    pins = (1U << channel) | (EPWM_Followers(epwm) & (2U << channel));
    EPWM_ChannelReset(epwm, channel);
    epwm->CTL1 = (epwm->CTL1 & ~typeMask) | type;
    epwm->CLKPSC[channel] = cfg->prescale - 1U;
    epwm->PERIOD[channel] = top;
    epwm->CMPDAT[channel] = cfg->duty;
    epwm->WGCTL0 = (epwm->WGCTL0 & ~(EPWM_WGCTL0_OF_CHANNEL << (channel * 2U))) | zero;
    epwm->WGCTL1 = (epwm->WGCTL1 & ~(EPWM_WGCTL1_OF_CHANNEL << (channel * 2U))) | compare;
    epwm->POLCTL = (epwm->POLCTL & ~pins) | ((cfg->inverted != 0U) ? pins : 0U);
    EPWM_ClearChannelFlags(epwm, channel);
    if (((epwm->CTL1 & typeMask) != type) || (epwm->CLKPSC[channel] != (cfg->prescale - 1U)) ||
        (epwm->PERIOD[channel] != top) || (epwm->CMPDAT[channel] != cfg->duty) ||
        ((epwm->WGCTL0 & (EPWM_WGCTL0_OF_CHANNEL << (channel * 2U))) != zero) ||
        ((epwm->WGCTL1 & (EPWM_WGCTL1_OF_CHANNEL << (channel * 2U))) != compare) ||
        ((epwm->POLCTL & pins) != ((cfg->inverted != 0U) ? pins : 0U)))
    {
        epwm->POEN &= ~pins; /* a generator that nobody configured must not drive them */
        EPWM_ChannelReject(epwm, channel);
        return SPL_ERR_HW; /* configuration not taken */
    }
    return SPL_OK;
}

/* A pair without its dead time must not run complementary, also not after a new EPWM_ChannelInit of
 * the even channel: independent, both channels rejected, both pins tri-state: the odd one would go
 * to a generator that nobody configured. */
static void EPWM_PairReject(EPWM_T *epwm, uint32_t pair)
{
    epwm->POEN &= ~(3U << (pair * 2U));
    epwm->CTL1 &= ~(EPWM_CTL1_OUTMODE0_Msk << pair);
    EPWM_ChannelReject(epwm, pair * 2U);
    EPWM_ChannelReject(epwm, (pair * 2U) + 1U);
}

SPL_Status EPWM_SetComplementary(EPWM_T *epwm, uint32_t pair, uint32_t enable, uint32_t deadTime)
{
    uint32_t mode;
    uint32_t inverted;
    uint32_t dead = 0U;
    uint32_t count = 0U;
    uint32_t even = pair * 2U;
    uint32_t odd = even + 1U;

    M460_REQUIRE_OK(EPWM_Check(epwm));
    SPL_REQUIRE(M460_RegistersUnlocked() != 0U, SPL_ERR_STATE);
    if ((pair >= EPWM_PAIR_COUNT) || (enable > 1U) || (deadTime > EPWM_DEADTIME_MAX) ||
        ((enable == 0U) && (deadTime != 0U)))
    {
        return SPL_ERR_PARAM; /* other fields, or a dead time that is not there */
    }
    if ((epwm->CNTEN & (3U << even)) != 0U)
    {
        return SPL_ERR_STATE; /* both switches of the power stage could conduct */
    }
    if ((enable != 0U) && (((epwm->MSKEN >> even) & 3U) != 0U) &&
        (((epwm->MSKEN >> even) & 3U) != 3U))
    {
        return SPL_ERR_STATE; /* one pin forced, its partner would follow the generator */
    }
    mode = enable << (EPWM_CTL1_OUTMODE0_Pos + pair);
    if (deadTime != 0U)
    {
        dead = (uint32_t)(EPWM_DTCTL_RDTEN0_Msk | EPWM_DTCTL_FDTEN0_Msk) << pair;
        count = deadTime - 1U;
    }
    epwm->RDTCNT[pair] = count;
    epwm->FDTCNT[pair] = count;
    epwm->DTCTL = (epwm->DTCTL & ~(EPWM_DTCTL_OF_PAIR << pair)) | dead;
    if ((epwm->RDTCNT[pair] != count) || (epwm->FDTCNT[pair] != count) ||
        ((epwm->DTCTL & (EPWM_DTCTL_OF_PAIR << pair)) != dead))
    {
        EPWM_PairReject(epwm, pair);
        return SPL_ERR_HW; /* dead time not taken (register lock) */
    }
    if (enable != 0U)
    {
        /* the odd comparator becomes a second one of the even channel: no event from it */
        EPWM_ChannelReject(epwm, odd); /* independent again, it needs EPWM_ChannelInit */
        epwm->WGCTL0 &= ~(EPWM_WGCTL0_OF_CHANNEL << (odd * 2U));
        epwm->WGCTL1 &= ~(EPWM_WGCTL1_OF_CHANNEL << (odd * 2U));
        epwm->CMPDAT[odd] = 0U;
        /* the inversion of the even channel for both pins: with different ones both are on together
         * (HW-068) */
        inverted = ((epwm->POLCTL >> even) & 1U) << odd;
        epwm->POLCTL = (epwm->POLCTL & ~(1U << odd)) | inverted;
        EPWM_ClearChannelFlags(epwm, odd);
        if (((epwm->WGCTL0 & (EPWM_WGCTL0_OF_CHANNEL << (odd * 2U))) != 0U) ||
            ((epwm->WGCTL1 & (EPWM_WGCTL1_OF_CHANNEL << (odd * 2U))) != 0U) ||
            ((epwm->POLCTL & (1U << odd)) != inverted))
        {
            EPWM_PairReject(epwm, pair);
            return SPL_ERR_HW;
        }
    }
    else if (EPWM_IsFollower(epwm, odd) != 0U)
    {
        epwm->POEN &= ~(1U << odd); /* its own generator is not configured */
    }
    else
    {
        /* was independent: the odd channel keeps its generator and its pin */
    }
    epwm->CTL1 = (epwm->CTL1 & ~(EPWM_CTL1_OUTMODE0_Msk << pair)) | mode;
    if ((epwm->CTL1 & (EPWM_CTL1_OUTMODE0_Msk << pair)) != mode)
    {
        EPWM_PairReject(epwm, pair);
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status EPWM_SetDuty(EPWM_T *epwm, uint32_t channel, uint32_t duty)
{
    uint32_t period;

    M460_REQUIRE_OK(EPWM_Check(epwm));
    if (channel >= EPWM_CHANNEL_COUNT)
    {
        return SPL_ERR_PARAM; /* another register */
    }
    if ((EPWM_IsFollower(epwm, channel) != 0U) || (EPWM_IsGenerator(epwm, channel) == 0U))
    {
        return SPL_ERR_STATE; /* the even channel makes both pins; or no generator here */
    }
    period = epwm->PERIOD[channel];
    if ((epwm->CTL1 & (EPWM_CTL1_CNTTYPE0_Msk << (channel * 2U))) == 0U)
    {
        period++; /* edge-aligned: period - 1 in the register */
    }
    if ((duty > period) || (duty > EPWM_PERIOD_MAX))
    {
        return SPL_ERR_PARAM; /* more than 100 %, or truncated to a small duty */
    }
    epwm->CMPDAT[channel] = duty;
    return SPL_OK;
}

SPL_Status EPWM_SetPeriod(EPWM_T *epwm, uint32_t channel, uint32_t period, uint32_t duty)
{
    uint32_t top;

    M460_REQUIRE_OK(EPWM_Check(epwm));
    if ((channel >= EPWM_CHANNEL_COUNT) || (period < 2U) || (period > EPWM_PERIOD_MAX) ||
        (duty > period))
    {
        return SPL_ERR_PARAM; /* another register, or a truncated value */
    }
    if ((EPWM_IsFollower(epwm, channel) != 0U) || (EPWM_IsGenerator(epwm, channel) == 0U))
    {
        return SPL_ERR_STATE; /* its counter is not used, or no generator here */
    }
    top =
        ((epwm->CTL1 & (EPWM_CTL1_CNTTYPE0_Msk << (channel * 2U))) == 0U) ? (period - 1U) : period;
    /* a period end between the two writes shows the longer of the two periods, with the new duty
     * when it is the old period and with the old duty when it is the new one; never the old duty in
     * a shorter period, which can be 100 % */
    if (top < epwm->PERIOD[channel])
    {
        epwm->CMPDAT[channel] = duty;
        epwm->PERIOD[channel] = top;
    }
    else
    {
        epwm->PERIOD[channel] = top;
        epwm->CMPDAT[channel] = duty;
    }
    return SPL_OK;
}

SPL_Status EPWM_EnableOutputs(EPWM_T *epwm, uint32_t channels)
{
    M460_REQUIRE_OK(EPWM_Check(epwm));
    if (EPWM_ChannelsValid(channels) == 0U)
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    if (EPWM_Configured(epwm, channels) == 0U)
    {
        return SPL_ERR_STATE; /* the pin would show an unknown level */
    }
    epwm->POEN |= channels;
    return SPL_OK;
}

SPL_Status EPWM_DisableOutputs(EPWM_T *epwm, uint32_t channels)
{
    M460_REQUIRE_OK(EPWM_Check(epwm));
    if (EPWM_ChannelsValid(channels) == 0U)
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    epwm->POEN &= ~channels;
    return SPL_OK;
}

SPL_Status EPWM_ForceLevels(EPWM_T *epwm, uint32_t channels, uint32_t levels)
{
    M460_REQUIRE_OK(EPWM_Check(epwm));
    if (EPWM_ChannelsValid(channels) == 0U)
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    if ((levels & ~channels) != 0U)
    {
        return SPL_ERR_PARAM; /* the level of another channel would change */
    }
    epwm->MSK = (epwm->MSK & ~channels) | levels; /* level first, then the switch to it */
    epwm->MSKEN |= channels;
    return SPL_OK;
}

SPL_Status EPWM_ReleaseLevels(EPWM_T *epwm, uint32_t channels)
{
    M460_REQUIRE_OK(EPWM_Check(epwm));
    if (EPWM_ChannelsValid(channels) == 0U)
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    epwm->MSKEN &= ~channels;
    return SPL_OK;
}

SPL_Status EPWM_StartChannels(EPWM_T *epwm, uint32_t channels)
{
    uint32_t counting;

    M460_REQUIRE_OK(EPWM_Check(epwm));
    if (EPWM_ChannelsValid(channels) == 0U)
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    counting = channels & ~EPWM_Followers(epwm);
    if ((counting == 0U) || (EPWM_Configured(epwm, counting) == 0U))
    {
        return SPL_ERR_STATE; /* nothing would count, or a channel without a good configuration */
    }
    epwm->CNTEN |= counting;
    return SPL_OK;
}

SPL_Status EPWM_StopChannels(EPWM_T *epwm, uint32_t channels)
{
    uint32_t stopping;

    M460_REQUIRE_OK(EPWM_Check(epwm));
    if (EPWM_ChannelsValid(channels) == 0U)
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    stopping = channels & ~EPWM_Followers(epwm);
    if (stopping == 0U)
    {
        return SPL_ERR_STATE; /* only followers: their pair counts on the even channel */
    }
    epwm->CNTEN &= ~stopping;
    return SPL_OK;
}

SPL_Status EPWM_ConfigSyncStart(EPWM_T *epwm, uint32_t channels, uint32_t source)
{
    uint32_t counting;

    M460_REQUIRE_OK(EPWM_Check(epwm));
    if (((channels & ~EPWM_CHANNELS_ALL) != 0U) || (source > EPWM_SYNC_FROM_BPWM1))
    {
        return SPL_ERR_PARAM; /* reserved bits */
    }
    counting = channels & ~EPWM_Followers(epwm);
    if (((channels != 0U) && (counting == 0U)) || (EPWM_Configured(epwm, counting) == 0U))
    {
        return SPL_ERR_STATE; /* nothing would start, or a channel without a good configuration */
    }
    epwm->SSCTL = counting | (source << EPWM_SSCTL_SSRC_Pos);
    return SPL_OK;
}

SPL_Status EPWM_TriggerSyncStart(EPWM_T *epwm)
{
    M460_REQUIRE_OK(EPWM_Check(epwm));
    epwm->SSTRG = EPWM_SSTRG_CNTSEN_Msk;
    return SPL_OK;
}

SPL_Status EPWM_ConfigBrake(EPWM_T *epwm, uint32_t pair, const EPWM_BrakeTypeDef *cfg)
{
    uint32_t control;
    uint32_t enable;

    M460_REQUIRE_OK(EPWM_Check(epwm));
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(M460_RegistersUnlocked() != 0U, SPL_ERR_STATE);
    if ((pair >= EPWM_PAIR_COUNT) || ((cfg->sources & ~EPWM_BRAKE_SOURCES_ALL) != 0U) ||
        (cfg->evenAction > EPWM_BRAKE_HIGH) || (cfg->oddAction > EPWM_BRAKE_HIGH) ||
        (cfg->interrupt > 1U))
    {
        return SPL_ERR_PARAM; /* a protection that is not the requested one */
    }
    control = cfg->sources | (cfg->evenAction << EPWM_BRKCTL0_1_BRKAEVEN_Pos) |
              (cfg->oddAction << EPWM_BRKCTL0_1_BRKAODD_Pos);
    enable = (cfg->interrupt != 0U) ? (EPWM_INTEN1_OF_PAIR << pair) : 0U;
    epwm->BRKCTL[pair] = control;
    epwm->INTEN1 = (epwm->INTEN1 & ~(EPWM_INTEN1_OF_PAIR << pair)) | enable;
    if ((epwm->BRKCTL[pair] != control) ||
        ((epwm->INTEN1 & (EPWM_INTEN1_OF_PAIR << pair)) != enable))
    {
        return SPL_ERR_HW; /* no protection: register lock */
    }
    return SPL_OK;
}

SPL_Status EPWM_ConfigBrakePin(EPWM_T *epwm, uint32_t pin, uint32_t activeLow, uint32_t filter,
                               uint32_t divider)
{
    uint32_t value;

    M460_REQUIRE_OK(EPWM_Check(epwm));
    if ((pin > 1U) || (activeLow > 1U) || (filter > 8U) || (divider > 7U))
    {
        return SPL_ERR_PARAM; /* the fields of the other brake pin */
    }
    value = activeLow << EPWM_BNF_BRK0PINV_Pos;
    if (filter != 0U)
    {
        value |= ((filter - 1U) << EPWM_BNF_BRK0FCNT_Pos) | (divider << EPWM_BNF_BRK0NFSEL_Pos) |
                 EPWM_BNF_BRK0NFEN_Msk;
    }
    epwm->BNF =
        (epwm->BNF & ~((0xFFU | EPWM_BNF_BK0SRC_Msk) << (pin * 8U))) | (value << (pin * 8U));
    return SPL_OK;
}

SPL_Status EPWM_TriggerBrake(EPWM_T *epwm, uint32_t pair)
{
    M460_REQUIRE_OK(EPWM_Check(epwm));
    SPL_REQUIRE(M460_RegistersUnlocked() != 0U, SPL_ERR_STATE);
    if (pair >= EPWM_PAIR_COUNT)
    {
        return SPL_ERR_PARAM; /* the level brake of another pair */
    }
    epwm->SWBRK = (uint32_t)EPWM_SWBRK_BRKETRG0_Msk << pair;
    (void)epwm->INTSTS1; /* the flag shows from the second read on (HW-045) */
    if ((epwm->INTSTS1 & (EPWM_INTSTS1_BRKEIF0_Msk << (pair * 2U))) == 0U)
    {
        return SPL_ERR_HW; /* not braked: register lock */
    }
    return SPL_OK;
}

SPL_Status EPWM_ReleaseBrake(EPWM_T *epwm, uint32_t pair)
{
    M460_REQUIRE_OK(EPWM_Check(epwm));
    SPL_REQUIRE(M460_RegistersUnlocked() != 0U, SPL_ERR_STATE);
    if (pair >= EPWM_PAIR_COUNT)
    {
        return SPL_ERR_PARAM;
    }
    epwm->INTSTS1 = EPWM_BRAKE_FLAGS_OF_PAIR << (pair * 2U); /* write-1-to-clear */
    (void)epwm->INTSTS1; /* a source that is still active shows from the second read on (HW-045) */
    if ((epwm->INTSTS1 & (EPWM_BRAKE_FLAGS_OF_PAIR << (pair * 2U))) != 0U)
    {
        return SPL_ERR_HW; /* still braked: source active or register lock */
    }
    return SPL_OK;
}

SPL_Status EPWM_ReadBrakeFlags(EPWM_T *epwm, uint32_t *flags)
{
    M460_REQUIRE_OK(EPWM_Check(epwm));
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    *flags = epwm->INTSTS1;
    return SPL_OK;
}

SPL_Status EPWM_SetAdcTrigger(EPWM_T *epwm, uint32_t channel, uint32_t trigger)
{
    uint32_t field = 0U;

    M460_REQUIRE_OK(EPWM_Check(epwm));
    if ((channel >= EPWM_CHANNEL_COUNT) || (trigger > EPWM_ADC_TRIGGER_COMPARE_DOWN))
    {
        return SPL_ERR_PARAM; /* the trigger of another channel */
    }
    if (trigger != EPWM_ADC_TRIGGER_OFF)
    {
        if ((EPWM_IsFollower(epwm, channel) != 0U) || (epwm->PERIOD[channel] == 0U))
        {
            return SPL_ERR_STATE; /* this event never happens */
        }
        field = EPWM_EADCTS0_TRGEN0_Msk | ((trigger - 1U) + ((channel & 1U) * 5U));
    }
    if (channel < 4U)
    {
        epwm->EADCTS0 = (epwm->EADCTS0 & ~(0xFFU << (channel * 8U))) | (field << (channel * 8U));
    }
    else
    {
        epwm->EADCTS1 =
            (epwm->EADCTS1 & ~(0xFFU << ((channel - 4U) * 8U))) | (field << ((channel - 4U) * 8U));
    }
    return SPL_OK;
}

SPL_Status EPWM_EnableInterrupts(EPWM_T *epwm, uint32_t events)
{
    uint32_t channels;

    M460_REQUIRE_OK(EPWM_Check(epwm));
    if ((events == 0U) || ((events & ~EPWM_EVENTS_ALL) != 0U))
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    channels = (events | (events >> 8) | (events >> 16) | (events >> 24)) & EPWM_CHANNELS_ALL;
    if (((channels & EPWM_Followers(epwm)) != 0U) || (EPWM_Configured(epwm, channels) == 0U))
    {
        return SPL_ERR_STATE; /* events that never happen */
    }
    epwm->INTEN0 |= events;
    return SPL_OK;
}

SPL_Status EPWM_DisableInterrupts(EPWM_T *epwm, uint32_t events)
{
    M460_REQUIRE_OK(EPWM_Check(epwm));
    if ((events == 0U) || ((events & ~EPWM_EVENTS_ALL) != 0U))
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    epwm->INTEN0 &= ~events;
    return SPL_OK;
}

SPL_Status EPWM_ReadFlags(EPWM_T *epwm, uint32_t *events)
{
    M460_REQUIRE_OK(EPWM_Check(epwm));
    SPL_REQUIRE(events != NULL, SPL_ERR_PARAM);
    *events = epwm->INTSTS0 & EPWM_EVENTS_ALL;
    return SPL_OK;
}

SPL_Status EPWM_ClearFlags(EPWM_T *epwm, uint32_t events)
{
    M460_REQUIRE_OK(EPWM_Check(epwm));
    if ((events == 0U) || ((events & ~EPWM_EVENTS_ALL) != 0U))
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    epwm->INTSTS0 = events; /* write-1-to-clear: direct write */
    (void)epwm->INTSTS0;    /* read-back: the clear has reached the register (METHOD 1.7) */
    return SPL_OK;
}

SPL_Status EPWM_CaptureInit(EPWM_T *epwm, uint32_t channel, uint32_t prescale)
{
    uint32_t typeMask;

    M460_REQUIRE_OK(EPWM_Check(epwm));
    if ((channel >= EPWM_CHANNEL_COUNT) || (prescale == 0U) || (prescale > EPWM_PRESCALE_MAX))
    {
        return SPL_ERR_PARAM; /* another register, or a wrapped divider */
    }
    if ((epwm->CNTEN & (1U << channel)) != 0U)
    {
        return SPL_ERR_STATE; /* a generator uses this counter, or a measurement runs */
    }
    if (EPWM_IsFollower(epwm, channel) != 0U)
    {
        return SPL_ERR_STATE; /* its own counter is not used: the even channel makes both pins */
    }
    typeMask = ((uint32_t)EPWM_CTL1_CNTTYPE0_Msk << (channel * 2U)) |
               ((uint32_t)EPWM_CNTMODE_OF_CHANNEL << channel);
    EPWM_ChannelReset(epwm, channel);
    epwm->CTL1 &= ~typeMask; /* up, continuous */
    epwm->CLKPSC[channel] = prescale - 1U;
    epwm->PERIOD[channel] = EPWM_CAPTURE_TOP;
    epwm->CAPCTL |= EPWM_CAPCTL_CAPEN0_Msk << channel;
    epwm->CAPINEN |= 1U << channel;
    EPWM_ClearChannelFlags(epwm, channel);
    if (((epwm->CTL1 & typeMask) != 0U) || (epwm->CLKPSC[channel] != (prescale - 1U)) ||
        (epwm->PERIOD[channel] != EPWM_CAPTURE_TOP) ||
        ((epwm->CAPCTL & (EPWM_CAPCTL_CAPEN0_Msk << channel)) == 0U) ||
        ((epwm->CAPINEN & (1U << channel)) == 0U))
    {
        EPWM_ChannelReject(epwm, channel);
        return SPL_ERR_HW; /* configuration not taken */
    }
    return SPL_OK;
}

SPL_Status EPWM_ReadCapture(EPWM_T *epwm, uint32_t channel, uint32_t *rising, uint32_t *falling)
{
    M460_REQUIRE_OK(EPWM_Check(epwm));
    SPL_REQUIRE((rising != NULL) && (falling != NULL), SPL_ERR_PARAM);
    if (channel >= EPWM_CHANNEL_COUNT)
    {
        return SPL_ERR_PARAM; /* another register */
    }
    *rising = epwm->CAPDAT[channel].RCAPDAT;
    *falling = epwm->CAPDAT[channel].FCAPDAT;
    return SPL_OK;
}

SPL_Status EPWM_SetCaptureInterrupts(EPWM_T *epwm, uint32_t captures)
{
    M460_REQUIRE_OK(EPWM_Check(epwm));
    if ((captures & ~EPWM_CAPTURE_ALL) != 0U)
    {
        return SPL_ERR_PARAM; /* reserved bits */
    }
    if (((captures | (captures >> 8)) & EPWM_CHANNELS_ALL & ~epwm->CAPINEN) != 0U)
    {
        return SPL_ERR_STATE; /* this edge is never seen */
    }
    epwm->CAPIEN = captures;
    return SPL_OK;
}

SPL_Status EPWM_ReadCaptureFlags(EPWM_T *epwm, uint32_t *captures, uint32_t *lost)
{
    M460_REQUIRE_OK(EPWM_Check(epwm));
    SPL_REQUIRE((captures != NULL) && (lost != NULL), SPL_ERR_PARAM);
    *lost = epwm->CAPSTS & EPWM_CAPTURE_ALL; /* before the flags: an edge in between is not lost */
    *captures = epwm->CAPIF & EPWM_CAPTURE_ALL;
    return SPL_OK;
}

SPL_Status EPWM_ClearCaptureFlags(EPWM_T *epwm, uint32_t captures)
{
    M460_REQUIRE_OK(EPWM_Check(epwm));
    if ((captures == 0U) || ((captures & ~EPWM_CAPTURE_ALL) != 0U))
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    epwm->CAPIF = captures; /* write-1-to-clear: direct write */
    (void)epwm->CAPIF;      /* read-back: the clear has reached the register (METHOD 1.7) */
    return SPL_OK;
}
