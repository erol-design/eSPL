/* I2S / PCM audio interface driver, see Inc/m460_i2s.h and Docs/v0.1_I2S_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_i2s.h"
#include "m460_priv.h"

#define I2S_DIRECTIONS_ALL (I2S_DIRECTION_TX | I2S_DIRECTION_RX)
/* Interrupt enable bits lie 8 below the flags. */
#define I2S_ENABLE_SHIFT 8U
/* Largest difference of a computed sample rate: one part in 8. */
#define I2S_RATE_ERROR_PART 8U

M460_STATIC_ASSERT(I2S_DIRECTION_TX == I2S_CTL0_TXEN_Msk, i2s_direction_tx);
M460_STATIC_ASSERT(I2S_DIRECTION_RX == I2S_CTL0_RXEN_Msk, i2s_direction_rx);
M460_STATIC_ASSERT(I2S_EVENTS_ALL ==
                       ((I2S_IEN_RXUDFIEN_Msk | I2S_IEN_RXOVFIEN_Msk | I2S_IEN_RXTHIEN_Msk |
                         I2S_IEN_TXUDFIEN_Msk | I2S_IEN_TXOVFIEN_Msk | I2S_IEN_TXTHIEN_Msk)
                        << I2S_ENABLE_SHIFT),
                   i2s_events);

static SPL_Status I2S_Check(const I2S_T *i2s)
{
    if (i2s == I2S0)
    {
        return ((CLK->APBCLK0 & CLK_APBCLK0_I2S0CKEN_Msk) != 0U) ? SPL_OK : SPL_ERR_STATE;
    }
    if (i2s == I2S1)
    {
        return ((CLK->APBCLK1 & CLK_APBCLK1_I2S1CKEN_Msk) != 0U) ? SPL_OK : SPL_ERR_STATE;
    }
    return SPL_ERR_PARAM;
}

/* 1 for 8, 16, 24 and 32. */
static uint32_t I2S_IsWidth(uint32_t bits)
{
    return ((bits >= 8U) && (bits <= 32U) && ((bits % 8U) == 0U)) ? 1U : 0U;
}

/* 1 when the combination exists. */
static uint32_t I2S_IsConfig(const I2S_InitTypeDef *cfg)
{
    if ((cfg->role > I2S_ROLE_SLAVE) || (cfg->format > I2S_FRAME_PCM_LSB) || (cfg->format == 3U) ||
        (I2S_IsWidth(cfg->dataBits) == 0U) || (I2S_IsWidth(cfg->channelBits) == 0U) ||
        (cfg->channelBits < cfg->dataBits))
    {
        return 0U;
    }
    if ((cfg->channels != 2U) &&
        ((cfg->format < I2S_FRAME_PCM) || (cfg->dataBits == 8U) || (cfg->channels < 4U) ||
         (cfg->channels > 8U) || ((cfg->channels % 2U) != 0U)))
    {
        return 0U;
    }
    if ((cfg->evenLow > 1U) || ((cfg->evenLow == 1U) && (cfg->dataBits > 16U)) ||
        (cfg->longSync > 1U) ||
        ((cfg->longSync == 1U) &&
         ((cfg->role != I2S_ROLE_MASTER) || (cfg->format < I2S_FRAME_PCM))) ||
        (cfg->bitClockDivider < 2U) || (cfg->bitClockDivider > 1024U) ||
        ((cfg->bitClockDivider % 2U) != 0U))
    {
        return 0U;
    }
    if ((cfg->mainClockDivider > 126U) ||
        ((cfg->mainClockDivider > 1U) && ((cfg->mainClockDivider % 2U) != 0U)) ||
        (cfg->txThreshold > 15U) || (cfg->rxThreshold > 15U) ||
        ((cfg->interrupts & ~I2S_EVENTS_ALL) != 0U))
    {
        return 0U;
    }
    return 1U;
}

SPL_Status I2S_StructInit(I2S_InitTypeDef *cfg)
{
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    cfg->role = I2S_ROLE_MASTER;
    cfg->format = I2S_FRAME_PHILIPS;
    cfg->dataBits = 16U;
    cfg->channelBits = 16U;
    cfg->channels = 2U;
    cfg->evenLow = 0U;
    cfg->longSync = 0U;
    cfg->bitClockDivider = 1024U;
    cfg->mainClockDivider = 0U;
    cfg->txThreshold = 8U;
    cfg->rxThreshold = 7U;
    cfg->interrupts = 0U;
    return SPL_OK;
}

SPL_Status I2S_CalcBitClockDivider(uint32_t kernelHz, uint32_t sampleHz, uint32_t frameBits,
                                   uint32_t *divider, uint32_t *actualHz)
{
    uint64_t twoBits;
    uint64_t half;
    uint64_t got;
    uint64_t error;

    SPL_REQUIRE((divider != NULL) && (actualHz != NULL), SPL_ERR_PARAM);
    if ((sampleHz == 0U) || (frameBits < 16U) || (frameBits > 256U))
    {
        return SPL_ERR_PARAM; /* division by zero, or no frame of this unit */
    }
    twoBits = 2U * (uint64_t)sampleHz * frameBits;
    half = (kernelHz + (twoBits / 2U)) / twoBits;
    if ((half == 0U) || (half > 512U))
    {
        /* 1024 is the 9-bit field of the vendor header; the manual shows 10 bits, not used here */
        return SPL_ERR_PARAM; /* 0, or above the divider range of I2S_InitTypeDef */
    }
    got = twoBits * half; /* the kernel clock this divider would need */
    error = (got > kernelHz) ? (got - kernelHz) : (kernelHz - got);
    if ((error * I2S_RATE_ERROR_PART) > got)
    {
        return SPL_ERR_PARAM; /* no divider near the rate */
    }
    *divider = 2U * (uint32_t)half;
    *actualHz = kernelHz / (*divider * frameBits);
    return SPL_OK;
}

SPL_Status I2S_Init(I2S_T *i2s, const I2S_InitTypeDef *cfg)
{
    uint32_t control;
    uint32_t levels;
    uint32_t dividers;

    M460_REQUIRE_OK(I2S_Check(i2s));
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    if (I2S_IsConfig(cfg) == 0U)
    {
        return SPL_ERR_PARAM; /* other fields, or a frame the other side does not expect */
    }
    if ((i2s->CTL0 & I2S_CTL0_I2SEN_Msk) != 0U)
    {
        return SPL_ERR_STATE; /* a running frame would be cut */
    }
    control = (cfg->role << I2S_CTL0_SLAVE_Pos) | (cfg->format << I2S_CTL0_FORMAT_Pos) |
              (((cfg->dataBits / 8U) - 1U) << I2S_CTL0_DATWIDTH_Pos) |
              (((cfg->channelBits / 8U) - 1U) << I2S_CTL0_CHWIDTH_Pos) |
              (((cfg->channels / 2U) - 1U) << I2S_CTL0_TDMCHNUM_Pos) |
              (cfg->evenLow << I2S_CTL0_ORDER_Pos) | (cfg->longSync << I2S_CTL0_PCMSYNC_Pos);
    if (cfg->mainClockDivider != 0U)
    {
        control |= I2S_CTL0_MCLKEN_Msk;
    }
    levels = (cfg->txThreshold << I2S_CTL1_TXTH_Pos) | (cfg->rxThreshold << I2S_CTL1_RXTH_Pos);
    dividers = (((cfg->bitClockDivider / 2U) - 1U) << I2S_CLKDIV_BCLKDIV_Pos) |
               ((cfg->mainClockDivider / 2U) << I2S_CLKDIV_MCLKDIV_Pos);

    i2s->IEN = 0U;
    i2s->CTL0 = control;
    i2s->CTL1 = levels;
    i2s->CLKDIV = dividers;
    i2s->CTL0 = control | I2S_CTL0_I2SEN_Msk;
    i2s->CTL0 = control | I2S_CTL0_I2SEN_Msk | I2S_CTL0_TXFBCLR_Msk | I2S_CTL0_RXFBCLR_Msk;
    i2s->STATUS0 = I2S_FLAGS_CLEARABLE; /* write-1-to-clear */
    if (((i2s->CTL0 & ~(I2S_CTL0_TXFBCLR_Msk | I2S_CTL0_RXFBCLR_Msk)) !=
         (control | I2S_CTL0_I2SEN_Msk)) ||
        (i2s->CTL1 != levels) || (i2s->CLKDIV != dividers))
    {
        i2s->CTL0 = 0U;
        return SPL_ERR_HW; /* configuration not taken */
    }
    i2s->IEN = cfg->interrupts >> I2S_ENABLE_SHIFT;
    return SPL_OK;
}

SPL_Status I2S_Disable(I2S_T *i2s)
{
    M460_REQUIRE_OK(I2S_Check(i2s));
    i2s->IEN = 0U;
    i2s->CTL0 = 0U;
    return SPL_OK;
}

/* 1 for a non-empty mask of directions. */
static uint32_t I2S_IsDirections(uint32_t directions)
{
    return ((directions != 0U) && ((directions & ~I2S_DIRECTIONS_ALL) == 0U)) ? 1U : 0U;
}

SPL_Status I2S_Start(I2S_T *i2s, uint32_t directions)
{
    M460_REQUIRE_OK(I2S_Check(i2s));
    if (I2S_IsDirections(directions) == 0U)
    {
        return SPL_ERR_PARAM; /* other control bits */
    }
    if ((i2s->CTL0 & I2S_CTL0_I2SEN_Msk) == 0U)
    {
        return SPL_ERR_STATE; /* not initialised */
    }
    i2s->CTL0 |= directions;
    return SPL_OK;
}

SPL_Status I2S_Stop(I2S_T *i2s, uint32_t directions)
{
    M460_REQUIRE_OK(I2S_Check(i2s));
    if (I2S_IsDirections(directions) == 0U)
    {
        return SPL_ERR_PARAM; /* other control bits */
    }
    i2s->CTL0 &= ~directions;
    return SPL_OK;
}

SPL_Status I2S_ClearFifos(I2S_T *i2s, uint32_t directions)
{
    M460_REQUIRE_OK(I2S_Check(i2s));
    if (I2S_IsDirections(directions) == 0U)
    {
        return SPL_ERR_PARAM; /* other control bits */
    }
    if ((i2s->CTL0 & I2S_CTL0_I2SEN_Msk) == 0U)
    {
        return SPL_ERR_STATE; /* not initialised; I2S_Init empties both */
    }
    if ((i2s->CTL0 & directions) != 0U)
    {
        return SPL_ERR_STATE; /* the channels of a running frame would swap */
    }
    /* clear bits: TX 18, RX 19, the direction bits 1 and 2 shifted by 17 */
    i2s->CTL0 |= directions << (I2S_CTL0_TXFBCLR_Pos - I2S_CTL0_TXEN_Pos);
    return SPL_OK;
}

SPL_Status I2S_WriteWord(I2S_T *i2s, uint32_t word)
{
    M460_REQUIRE_OK(I2S_Check(i2s));
    if ((i2s->CTL0 & I2S_CTL0_I2SEN_Msk) == 0U)
    {
        return SPL_ERR_STATE; /* the word would be lost */
    }
    if ((i2s->STATUS0 & I2S_STATUS0_TXFULL_Msk) != 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    i2s->TXFIFO = word;
    return SPL_OK;
}

SPL_Status I2S_ReadWord(I2S_T *i2s, uint32_t *word)
{
    M460_REQUIRE_OK(I2S_Check(i2s));
    SPL_REQUIRE(word != NULL, SPL_ERR_PARAM);
    if ((i2s->STATUS0 & I2S_STATUS0_RXEMPTY_Msk) != 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    *word = i2s->RXFIFO;
    return SPL_OK;
}

SPL_Status I2S_EnableDma(I2S_T *i2s, uint32_t directions)
{
    M460_REQUIRE_OK(I2S_Check(i2s));
    if (I2S_IsDirections(directions) == 0U)
    {
        return SPL_ERR_PARAM; /* other control bits */
    }
    if ((i2s->CTL0 & I2S_CTL0_I2SEN_Msk) == 0U)
    {
        return SPL_ERR_STATE; /* the words would be lost */
    }
    /* request bits: TX 20, RX 21 */
    i2s->CTL0 |= directions << (I2S_CTL0_TXPDMAEN_Pos - I2S_CTL0_TXEN_Pos);
    return SPL_OK;
}

SPL_Status I2S_DisableDma(I2S_T *i2s, uint32_t directions)
{
    M460_REQUIRE_OK(I2S_Check(i2s));
    if (I2S_IsDirections(directions) == 0U)
    {
        return SPL_ERR_PARAM; /* other control bits */
    }
    i2s->CTL0 &= ~(directions << (I2S_CTL0_TXPDMAEN_Pos - I2S_CTL0_TXEN_Pos));
    return SPL_OK;
}

SPL_Status I2S_SetMute(I2S_T *i2s, uint32_t muted)
{
    M460_REQUIRE_OK(I2S_Check(i2s));
    if (muted > 1U)
    {
        return SPL_ERR_PARAM; /* the width field */
    }
    if ((i2s->CTL0 & I2S_CTL0_I2SEN_Msk) == 0U)
    {
        return SPL_ERR_STATE; /* not initialised */
    }
    i2s->CTL0 = (i2s->CTL0 & ~I2S_CTL0_MUTE_Msk) | (muted << I2S_CTL0_MUTE_Pos);
    return SPL_OK;
}

SPL_Status I2S_ReadStatus(I2S_T *i2s, uint32_t *flags, uint32_t *txWords, uint32_t *rxWords)
{
    uint32_t levels;

    M460_REQUIRE_OK(I2S_Check(i2s));
    SPL_REQUIRE((flags != NULL) && (txWords != NULL) && (rxWords != NULL), SPL_ERR_PARAM);
    *flags = i2s->STATUS0 & (I2S_EVENTS_ALL | I2S_FLAG_TX_BUSY);
    levels = i2s->STATUS1;
    *txWords = (levels & I2S_STATUS1_TXCNT_Msk) >> I2S_STATUS1_TXCNT_Pos;
    *rxWords = (levels & I2S_STATUS1_RXCNT_Msk) >> I2S_STATUS1_RXCNT_Pos;
    return SPL_OK;
}

SPL_Status I2S_ClearFlags(I2S_T *i2s, uint32_t flags)
{
    M460_REQUIRE_OK(I2S_Check(i2s));
    if (((flags & I2S_FLAGS_CLEARABLE) == 0U) ||
        ((flags & ~(I2S_EVENTS_ALL | I2S_FLAG_TX_BUSY)) != 0U))
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    i2s->STATUS0 = flags & I2S_FLAGS_CLEARABLE; /* write-1-to-clear */
    (void)i2s->STATUS0;                         /* the write has arrived when the handler returns */
    return SPL_OK;
}
