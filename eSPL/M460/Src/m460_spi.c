/* SPI driver, see Inc/m460_spi.h and Docs/v0.1_SPI_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_spi.h"
#include "m460_priv.h"

#define SPI_STATES                                                                                 \
    (SPI_STATE_BUSY | SPI_STATE_SELECT_LEVEL | SPI_STATE_RX_EMPTY | SPI_STATE_RX_FULL |            \
     SPI_STATE_TX_EMPTY | SPI_STATE_TX_FULL)
#define SPI_FIFO_RESETS (SPI_FIFOCTL_RXRST_Msk | SPI_FIFOCTL_TXRST_Msk)
#define SPI_DMA_BOTH (SPI_DMA_TX | SPI_DMA_RX)
#define SPI_SELECT_ENABLES_ALL                                                                     \
    (SPI_SSCTL_SSACTIEN_Msk | SPI_SSCTL_SSINAIEN_Msk | SPI_SSCTL_SLVBEIEN_Msk |                    \
     SPI_SSCTL_SLVURIEN_Msk)
#define SPI_FIFO_ENABLES_ALL                                                                       \
    (SPI_FIFOCTL_RXTHIEN_Msk | SPI_FIFOCTL_TXTHIEN_Msk | SPI_FIFOCTL_RXTOIEN_Msk |                 \
     SPI_FIFOCTL_RXOVIEN_Msk | SPI_FIFOCTL_TXUFIEN_Msk)

/* The interrupt enables lie in three registers. */
static uint32_t SPI_CtlEnables(uint32_t events)
{
    return ((events & SPI_EVENT_UNIT) != 0U) ? SPI_CTL_UNITIEN_Msk : 0U;
}

static uint32_t SPI_SelectEnables(uint32_t events)
{
    uint32_t bits = 0U;

    bits |= ((events & SPI_EVENT_SELECT_ACTIVE) != 0U) ? SPI_SSCTL_SSACTIEN_Msk : 0U;
    bits |= ((events & SPI_EVENT_SELECT_INACTIVE) != 0U) ? SPI_SSCTL_SSINAIEN_Msk : 0U;
    bits |= ((events & SPI_EVENT_BIT_COUNT) != 0U) ? SPI_SSCTL_SLVBEIEN_Msk : 0U;
    bits |= ((events & SPI_EVENT_UNDERRUN) != 0U) ? SPI_SSCTL_SLVURIEN_Msk : 0U;
    return bits;
}

static uint32_t SPI_FifoEnables(uint32_t events)
{
    uint32_t bits = 0U;

    bits |= ((events & SPI_EVENT_RX_THRESHOLD) != 0U) ? SPI_FIFOCTL_RXTHIEN_Msk : 0U;
    bits |= ((events & SPI_EVENT_TX_THRESHOLD) != 0U) ? SPI_FIFOCTL_TXTHIEN_Msk : 0U;
    bits |= ((events & SPI_EVENT_RX_TIMEOUT) != 0U) ? SPI_FIFOCTL_RXTOIEN_Msk : 0U;
    bits |= ((events & SPI_EVENT_RX_OVERRUN) != 0U) ? SPI_FIFOCTL_RXOVIEN_Msk : 0U;
    bits |= ((events & SPI_EVENT_TX_UNDERFLOW) != 0U) ? SPI_FIFOCTL_TXUFIEN_Msk : 0U;
    return bits;
}

typedef struct
{
    const SPI_T *spi;
    const volatile uint32_t *clockRegister;
    uint32_t clockMask;
} SPI_Instance;

static const SPI_Instance s_instances[] = {
    {SPI0, &CLK->APBCLK0, CLK_APBCLK0_SPI0CKEN_Msk},
    {SPI1, &CLK->APBCLK0, CLK_APBCLK0_SPI1CKEN_Msk},
    {SPI2, &CLK->APBCLK0, CLK_APBCLK0_SPI2CKEN_Msk},
    {SPI3, &CLK->APBCLK1, CLK_APBCLK1_SPI3CKEN_Msk},
    {SPI4, &CLK->APBCLK1, CLK_APBCLK1_SPI4CKEN_Msk},
    {SPI5, &CLK->APBCLK2, CLK_APBCLK2_SPI5CKEN_Msk},
    {SPI6, &CLK->APBCLK2, CLK_APBCLK2_SPI6CKEN_Msk},
    {SPI7, &CLK->APBCLK2, CLK_APBCLK2_SPI7CKEN_Msk},
    {SPI8, &CLK->APBCLK2, CLK_APBCLK2_SPI8CKEN_Msk},
    {SPI9, &CLK->APBCLK2, CLK_APBCLK2_SPI9CKEN_Msk},
    {SPI10, &CLK->APBCLK2, CLK_APBCLK2_SPI10CKEN_Msk},
};

/* SPL_OK; PARAM: not an SPI instance; STATE: its module clock is off. */
static SPL_Status SPI_Check(const SPI_T *spi)
{
    uint32_t n;

    for (n = 0U; n < (sizeof(s_instances) / sizeof(s_instances[0])); n++)
    {
        if (s_instances[n].spi == spi)
        {
            return ((*s_instances[n].clockRegister & s_instances[n].clockMask) != 0U)
                       ? SPL_OK
                       : SPL_ERR_STATE;
        }
    }
    return SPL_ERR_PARAM;
}

static uint32_t SPI_ConfigValid(const SPI_InitTypeDef *cfg)
{
    uint32_t levels = (cfg->dataBits > 16U) ? 4U : 8U;
    uint32_t valid = 1U;

    if ((cfg->clockMode > SPI_CLOCK_MODE_3) || (cfg->dataBits < 4U) || (cfg->dataBits > 32U) ||
        (cfg->order > SPI_ORDER_LSB_FIRST) || (cfg->clockDivider == 0U) ||
        (cfg->clockDivider > SPI_CLOCK_DIVIDER_MAX) || (cfg->suspendClocks > 15U) ||
        (cfg->rxThreshold >= levels) || (cfg->txThreshold >= levels) ||
        ((cfg->interrupts & ~SPI_EVENTS_ALL) != 0U))
    {
        valid = 0U;
    }
    if (cfg->role == SPI_ROLE_MASTER)
    {
        valid = (cfg->select < SPI_SELECT_NONE) ? valid : 0U;
    }
    else if (cfg->role == SPI_ROLE_SLAVE)
    {
        if ((cfg->clockDivider != 1U) ||
            ((cfg->select > SPI_SELECT_ACTIVE_HIGH) && (cfg->select != SPI_SELECT_NONE)))
        {
            valid = 0U;
        }
    }
    else
    {
        valid = 0U;
    }
    return valid;
}

/* CLKPOL = CPOL; data changes on the edge that does not sample. */
static uint32_t SPI_ClockModeBits(uint32_t mode)
{
    uint32_t bits = (mode >= SPI_CLOCK_MODE_2) ? SPI_CTL_CLKPOL_Msk : 0U;

    return bits | (((mode == SPI_CLOCK_MODE_0) || (mode == SPI_CLOCK_MODE_3)) ? SPI_CTL_TXNEG_Msk
                                                                              : SPI_CTL_RXNEG_Msk);
}

static uint32_t SPI_SelectBits(uint32_t select)
{
    uint32_t bits;

    if (select == SPI_SELECT_NONE)
    {
        bits = SPI_SSCTL_SLV3WIRE_Msk;
    }
    else
    {
        bits = ((select & 1U) != 0U) ? SPI_SSCTL_SSACTPOL_Msk : 0U;
        if (select >= SPI_SELECT_AUTO_LOW)
        {
            bits |= SPI_SSCTL_AUTOSS_Msk | SPI_SSCTL_SS_Msk;
        }
    }
    return bits;
}

/* SPI_Init always sets one of the two edge bits; a failed SPI_Init leaves none. */
static uint32_t SPI_IsConfigured(const SPI_T *spi)
{
    return ((spi->CTL & (SPI_CTL_RXNEG_Msk | SPI_CTL_TXNEG_Msk)) != 0U) ? 1U : 0U;
}

SPL_Status SPI_StructInit(SPI_InitTypeDef *cfg)
{
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    cfg->role = SPI_ROLE_MASTER;
    cfg->clockMode = SPI_CLOCK_MODE_0;
    cfg->dataBits = 8U;
    cfg->order = SPI_ORDER_MSB_FIRST;
    cfg->select = SPI_SELECT_ACTIVE_LOW;
    cfg->clockDivider = SPI_CLOCK_DIVIDER_MAX;
    cfg->suspendClocks = 3U;
    cfg->rxThreshold = 0U;
    cfg->txThreshold = 0U;
    cfg->interrupts = 0U;
    return SPL_OK;
}

SPL_Status SPI_Init(SPI_T *spi, const SPI_InitTypeDef *cfg)
{
    uint32_t ctl;
    uint32_t ssctl;
    uint32_t fifo;

    M460_REQUIRE_OK(SPI_Check(spi));
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    if (SPI_ConfigValid(cfg) == 0U)
    {
        return SPL_ERR_PARAM; /* would spill into other fields, or a slave that samples too slowly
                               */
    }
    if ((spi->CTL & SPI_CTL_SPIEN_Msk) != 0U)
    {
        return SPL_ERR_STATE; /* enabled: SPI_Disable first */
    }
    if ((spi->STATUS & SPI_STATUS_SPIENSTS_Msk) != 0U)
    {
        return SPL_BUSY; /* disable in progress */
    }
    ctl = SPI_ClockModeBits(cfg->clockMode) | (cfg->suspendClocks << SPI_CTL_SUSPITV_Pos) |
          ((cfg->dataBits << SPI_CTL_DWIDTH_Pos) & SPI_CTL_DWIDTH_Msk) |
          (cfg->order << SPI_CTL_LSB_Pos) | (cfg->role << SPI_CTL_SLAVE_Pos) |
          SPI_CtlEnables(cfg->interrupts);
    ssctl = SPI_SelectBits(cfg->select) | SPI_SelectEnables(cfg->interrupts);
    fifo = (cfg->rxThreshold << SPI_FIFOCTL_RXTH_Pos) | (cfg->txThreshold << SPI_FIFOCTL_TXTH_Pos) |
           SPI_FifoEnables(cfg->interrupts);
    spi->PDMACTL = 0U;
    spi->CLKDIV = cfg->clockDivider - 1U;
    spi->STATUS = SPI_EVENTS_CLEARABLE; /* old events, before the interrupt enables */
    spi->SSCTL = ssctl;
    spi->CTL = ctl;
    spi->FIFOCTL = fifo | SPI_FIFO_RESETS;
    if ((spi->CLKDIV != (cfg->clockDivider - 1U)) || (spi->SSCTL != ssctl) || (spi->CTL != ctl) ||
        ((spi->FIFOCTL & ~SPI_FIFO_RESETS) != fifo))
    {
        spi->CTL = 0U;                               /* off: SPI_IsConfigured */
        spi->SSCTL = ssctl & SPI_SSCTL_SSACTPOL_Msk; /* inactive: an active high line stays low */
        spi->FIFOCTL = 0U;
        return SPL_ERR_HW; /* configuration not taken: no interrupt of it stays */
    }
    return SPL_OK;
}

SPL_Status SPI_Enable(SPI_T *spi)
{
    M460_REQUIRE_OK(SPI_Check(spi));
    if (SPI_IsConfigured(spi) == 0U)
    {
        return SPL_ERR_STATE; /* SPI_Init missing or failed: wrong clock mode */
    }
    if ((spi->STATUS & SPI_STATUS_TXRXRST_Msk) != 0U)
    {
        return SPL_BUSY; /* FIFO reset in progress */
    }
    if (((spi->CTL & SPI_CTL_SPIEN_Msk) == 0U) && ((spi->STATUS & SPI_STATUS_SPIENSTS_Msk) != 0U))
    {
        return SPL_BUSY; /* the last disable has not ended (SPIENSTS) */
    }
    spi->STATUS = SPI_EVENTS_CLEARABLE;
    spi->CTL |= SPI_CTL_SPIEN_Msk;
    if ((spi->CTL & SPI_CTL_SPIEN_Msk) == 0U)
    {
        return SPL_ERR_HW; /* not enabled */
    }
    return SPL_OK;
}

SPL_Status SPI_Disable(SPI_T *spi)
{
    uint32_t ctl;

    M460_REQUIRE_OK(SPI_Check(spi));
    ctl = spi->CTL;
    if (((ctl & (SPI_CTL_SPIEN_Msk | SPI_CTL_SLAVE_Msk)) == SPI_CTL_SPIEN_Msk) &&
        ((spi->STATUS & SPI_STATUS_BUSY_Msk) != 0U))
    {
        return SPL_BUSY; /* master: the word on the bus would be cut */
    }
    spi->PDMACTL = 0U;
    spi->CTL = ctl & ~SPI_CTL_SPIEN_Msk;
    return ((spi->STATUS & SPI_STATUS_SPIENSTS_Msk) != 0U) ? SPL_BUSY : SPL_OK;
}

SPL_Status SPI_ResetFifo(SPI_T *spi)
{
    M460_REQUIRE_OK(SPI_Check(spi));
    if ((spi->CTL & SPI_CTL_SPIEN_Msk) != 0U)
    {
        return SPL_ERR_STATE; /* enabled: FIFOCTL must not change (TRM 6.27.8 SPIEN) */
    }
    if ((spi->STATUS & SPI_STATUS_SPIENSTS_Msk) != 0U)
    {
        return SPL_BUSY; /* disable in progress */
    }
    if (SPI_IsConfigured(spi) == 0U)
    {
        return SPL_ERR_STATE; /* SPI_Init missing or failed */
    }
    spi->FIFOCTL |= SPI_FIFO_RESETS;
    return SPL_OK;
}

SPL_Status SPI_Write(SPI_T *spi, uint32_t data)
{
    M460_REQUIRE_OK(SPI_Check(spi));
    if ((spi->CTL & SPI_CTL_SPIEN_Msk) == 0U)
    {
        return SPL_ERR_STATE; /* disabled, also after a failed Init: the chip drops the word */
    }
    if ((spi->STATUS & SPI_STATUS_TXFULL_Msk) != 0U)
    {
        return SPL_BUSY; /* FIFO full */
    }
    spi->TX = data;
    return SPL_OK;
}

SPL_Status SPI_Read(SPI_T *spi, uint32_t *data)
{
    M460_REQUIRE_OK(SPI_Check(spi));
    SPL_REQUIRE(data != NULL, SPL_ERR_PARAM);
    if ((spi->STATUS & SPI_STATUS_RXEMPTY_Msk) != 0U)
    {
        return SPL_BUSY; /* FIFO empty */
    }
    *data = spi->RX;
    return SPL_OK;
}

SPL_Status SPI_ReadFlags(SPI_T *spi, uint32_t *flags)
{
    M460_REQUIRE_OK(SPI_Check(spi));
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    *flags = spi->STATUS & (SPI_EVENTS_ALL | SPI_STATES);
    return SPL_OK;
}

SPL_Status SPI_ClearFlags(SPI_T *spi, uint32_t flags)
{
    M460_REQUIRE_OK(SPI_Check(spi));
    if ((flags == 0U) || ((flags & ~SPI_EVENTS_CLEARABLE) != 0U))
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    spi->STATUS = flags; /* write-1-to-clear: direct write */
    (void)spi->STATUS;   /* read-back: the clear has reached the register (METHOD 1.7) */
    return SPL_OK;
}

SPL_Status SPI_SetInterrupts(SPI_T *spi, uint32_t events)
{
    uint32_t control = SPI_CtlEnables(events);
    uint32_t select = SPI_SelectEnables(events);
    uint32_t fifo = SPI_FifoEnables(events);

    M460_REQUIRE_OK(SPI_Check(spi));
    if ((events & ~SPI_EVENTS_ALL) != 0U)
    {
        return SPL_ERR_PARAM; /* a flag without an interrupt */
    }
    if ((events != 0U) && (SPI_IsConfigured(spi) == 0U))
    {
        return SPL_ERR_STATE; /* SPI_Init missing or failed; switching off is allowed */
    }
    /* A register whose enables do not change is not written: SPI_SetSelect and SPI_Enable of the
     * other context use two of them. */
    if ((spi->FIFOCTL & SPI_FIFO_ENABLES_ALL) != fifo)
    {
        spi->FIFOCTL = (spi->FIFOCTL & ~(SPI_FIFO_ENABLES_ALL | SPI_FIFO_RESETS)) | fifo;
    }
    if ((spi->SSCTL & SPI_SELECT_ENABLES_ALL) != select)
    {
        spi->SSCTL = (spi->SSCTL & ~SPI_SELECT_ENABLES_ALL) | select;
    }
    if ((spi->CTL & SPI_CTL_UNITIEN_Msk) != control)
    {
        spi->CTL = (spi->CTL & ~SPI_CTL_UNITIEN_Msk) | control;
    }
    return (((spi->FIFOCTL & SPI_FIFO_ENABLES_ALL) == fifo) &&
            ((spi->SSCTL & SPI_SELECT_ENABLES_ALL) == select) &&
            ((spi->CTL & SPI_CTL_UNITIEN_Msk) == control))
               ? SPL_OK
               : SPL_ERR_HW;
}

SPL_Status SPI_SetSelect(SPI_T *spi, uint32_t active)
{
    M460_REQUIRE_OK(SPI_Check(spi));
    if (active > 1U)
    {
        return SPL_ERR_PARAM; /* another field */
    }
    if ((active != 0U) && (SPI_IsConfigured(spi) == 0U))
    {
        return SPL_ERR_STATE; /* SPI_Init missing or failed; releasing the line is allowed */
    }
    if (((spi->CTL & SPI_CTL_SLAVE_Msk) != 0U) || ((spi->SSCTL & SPI_SSCTL_AUTOSS_Msk) != 0U))
    {
        return SPL_ERR_STATE; /* the line is not under program control */
    }
    if ((spi->STATUS & SPI_STATUS_BUSY_Msk) != 0U)
    {
        return SPL_BUSY; /* the last word is still on the bus */
    }
    if (active != 0U)
    {
        spi->SSCTL |= SPI_SSCTL_SS_Msk;
    }
    else
    {
        spi->SSCTL &= ~SPI_SSCTL_SS_Msk;
    }
    return SPL_OK;
}

SPL_Status SPI_DmaConfig(SPI_T *spi, uint32_t requests)
{
    uint32_t old;

    M460_REQUIRE_OK(SPI_Check(spi));
    if ((requests & ~SPI_DMA_BOTH) != 0U)
    {
        return SPL_ERR_PARAM; /* another function of the register */
    }
    if ((requests != SPI_DMA_NONE) && (SPI_IsConfigured(spi) == 0U))
    {
        return SPL_ERR_STATE; /* SPI_Init missing or failed */
    }
    old = spi->PDMACTL & SPI_DMA_BOTH;
    if (((spi->CTL & SPI_CTL_SLAVE_Msk) == 0U) &&
        (((old == SPI_DMA_RX) && (requests == SPI_DMA_BOTH)) ||
         ((old == SPI_DMA_BOTH) && (requests == SPI_DMA_RX))))
    {
        return SPL_ERR_STATE; /* master: RX on before TX or TX off before RX (TRM PDMACTL) */
    }
    spi->PDMACTL = requests;
    if ((spi->PDMACTL & SPI_DMA_BOTH) != requests)
    {
        return SPL_ERR_HW; /* requests not taken */
    }
    return SPL_OK;
}
