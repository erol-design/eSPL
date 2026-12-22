/* QSPI master driver, see Inc/m460_qspi.h and Docs/v0.1_QSPI_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_qspi.h"
#include "m460_priv.h"

#define QSPI_STATES                                                                                \
    (QSPI_STATE_BUSY | QSPI_STATE_RX_EMPTY | QSPI_STATE_RX_FULL | QSPI_STATE_TX_EMPTY |            \
     QSPI_STATE_TX_FULL)
/* Slave events are never enabled, but an old one must not stay. */
#define QSPI_FLAGS_OLD                                                                             \
    (QSPI_EVENTS_CLEARABLE | QSPI_STATUS_SSACTIF_Msk | QSPI_STATUS_SSINAIF_Msk |                   \
     QSPI_STATUS_SLVTOIF_Msk | QSPI_STATUS_SLVBEIF_Msk | QSPI_STATUS_SLVURIF_Msk |                 \
     QSPI_STATUS_TXUFIF_Msk)
#define QSPI_FIFO_RESETS (QSPI_FIFOCTL_RXRST_Msk | QSPI_FIFOCTL_TXRST_Msk)
#define QSPI_DMA_BOTH (QSPI_DMA_TX | QSPI_DMA_RX)
#define QSPI_FIFO_ENABLES_ALL                                                                      \
    (QSPI_FIFOCTL_RXTHIEN_Msk | QSPI_FIFOCTL_TXTHIEN_Msk | QSPI_FIFOCTL_RXTOIEN_Msk |              \
     QSPI_FIFOCTL_RXOVIEN_Msk)
#define QSPI_LINE_BITS (QSPI_CTL_DUALIOEN_Msk | QSPI_CTL_QUADIOEN_Msk | QSPI_CTL_DATDIR_Msk)

/* SPL_OK; PARAM: not a QSPI instance; STATE: its module clock is off. */
static SPL_Status QSPI_Check(const QSPI_T *qspi)
{
    uint32_t on;

    if (qspi == QSPI0)
    {
        on = CLK->APBCLK0 & CLK_APBCLK0_QSPI0CKEN_Msk;
    }
    else if (qspi == QSPI1)
    {
        on = CLK->APBCLK1 & CLK_APBCLK1_QSPI1CKEN_Msk;
    }
    else
    {
        return SPL_ERR_PARAM;
    }
    return (on != 0U) ? SPL_OK : SPL_ERR_STATE;
}

/* SPL_OK: the configuration may change (TRM CTL.SPIEN note). */
static SPL_Status QSPI_Stopped(const QSPI_T *qspi)
{
    if ((qspi->CTL & QSPI_CTL_SPIEN_Msk) != 0U)
    {
        return SPL_ERR_STATE; /* enabled: QSPI_Disable first */
    }
    return ((qspi->STATUS & QSPI_STATUS_SPIENSTS_Msk) != 0U) ? SPL_BUSY : SPL_OK;
}

static uint32_t QSPI_ConfigValid(const QSPI_InitTypeDef *cfg)
{
    return ((cfg->clockMode <= QSPI_CLOCK_MODE_3) && (cfg->dataBits >= 8U) &&
            (cfg->dataBits <= 32U) && ((cfg->dataBits % 8U) == 0U) && (cfg->clockDivider != 0U) &&
            (cfg->clockDivider <= QSPI_CLOCK_DIVIDER_MAX) && (cfg->suspendClocks <= 15U) &&
            (cfg->rxThreshold < QSPI_FIFO_LEVELS) && (cfg->txThreshold < QSPI_FIFO_LEVELS) &&
            ((cfg->interrupts & ~QSPI_EVENTS_ALL) == 0U))
               ? 1U
               : 0U;
}

/* CLKPOL = CPOL; data changes on the edge that does not sample. */
static uint32_t QSPI_ClockModeBits(uint32_t mode)
{
    uint32_t bits = (mode >= QSPI_CLOCK_MODE_2) ? QSPI_CTL_CLKPOL_Msk : 0U;

    return bits |
           (((mode == QSPI_CLOCK_MODE_0) || (mode == QSPI_CLOCK_MODE_3)) ? QSPI_CTL_TXNEG_Msk
                                                                         : QSPI_CTL_RXNEG_Msk);
}

static uint32_t QSPI_FifoEnables(uint32_t events)
{
    uint32_t bits = 0U;

    bits |= ((events & QSPI_EVENT_RX_THRESHOLD) != 0U) ? QSPI_FIFOCTL_RXTHIEN_Msk : 0U;
    bits |= ((events & QSPI_EVENT_TX_THRESHOLD) != 0U) ? QSPI_FIFOCTL_TXTHIEN_Msk : 0U;
    bits |= ((events & QSPI_EVENT_RX_TIMEOUT) != 0U) ? QSPI_FIFOCTL_RXTOIEN_Msk : 0U;
    bits |= ((events & QSPI_EVENT_RX_OVERRUN) != 0U) ? QSPI_FIFOCTL_RXOVIEN_Msk : 0U;
    return bits;
}

/* QSPI_Init always sets one of the two edge bits; a failed QSPI_Init leaves none. */
static uint32_t QSPI_IsConfigured(const QSPI_T *qspi)
{
    return ((qspi->CTL & (QSPI_CTL_RXNEG_Msk | QSPI_CTL_TXNEG_Msk)) != 0U) ? 1U : 0U;
}

SPL_Status QSPI_StructInit(QSPI_InitTypeDef *cfg)
{
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    cfg->clockMode = QSPI_CLOCK_MODE_0;
    cfg->dataBits = 8U;
    cfg->clockDivider = QSPI_CLOCK_DIVIDER_MAX;
    cfg->suspendClocks = 3U;
    cfg->rxThreshold = 0U;
    cfg->txThreshold = 0U;
    cfg->interrupts = 0U;
    return SPL_OK;
}

SPL_Status QSPI_Init(QSPI_T *qspi, const QSPI_InitTypeDef *cfg)
{
    uint32_t ctl;
    uint32_t fifo;
    SPL_Status st;

    M460_REQUIRE_OK(QSPI_Check(qspi));
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    if (QSPI_ConfigValid(cfg) == 0U)
    {
        return SPL_ERR_PARAM; /* would spill into other fields */
    }
    st = QSPI_Stopped(qspi);
    if (st != SPL_OK)
    {
        return st;
    }
    ctl = QSPI_ClockModeBits(cfg->clockMode) | (cfg->suspendClocks << QSPI_CTL_SUSPITV_Pos) |
          ((cfg->dataBits << QSPI_CTL_DWIDTH_Pos) & QSPI_CTL_DWIDTH_Msk);
    if ((cfg->interrupts & QSPI_EVENT_UNIT) != 0U)
    {
        ctl |= QSPI_CTL_UNITIEN_Msk;
    }
    fifo = (cfg->rxThreshold << QSPI_FIFOCTL_RXTH_Pos) |
           (cfg->txThreshold << QSPI_FIFOCTL_TXTH_Pos) | QSPI_FifoEnables(cfg->interrupts);
    qspi->PDMACTL = 0U;
    qspi->CLKDIV = cfg->clockDivider - 1U;
    qspi->STATUS = QSPI_FLAGS_OLD; /* old events, before the interrupt enables */
    qspi->SSCTL = 0U;              /* active low, inactive, under program control */
    qspi->CTL = ctl;
    qspi->FIFOCTL = fifo | QSPI_FIFO_RESETS;
    if ((qspi->CLKDIV != (cfg->clockDivider - 1U)) || (qspi->SSCTL != 0U) || (qspi->CTL != ctl) ||
        ((qspi->FIFOCTL & ~QSPI_FIFO_RESETS) != fifo))
    {
        qspi->CTL = 0U; /* off: QSPI_IsConfigured */
        qspi->FIFOCTL = 0U;
        return SPL_ERR_HW; /* configuration not taken: no interrupt of it stays */
    }
    return SPL_OK;
}

SPL_Status QSPI_Enable(QSPI_T *qspi)
{
    M460_REQUIRE_OK(QSPI_Check(qspi));
    if (QSPI_IsConfigured(qspi) == 0U)
    {
        return SPL_ERR_STATE; /* QSPI_Init missing or failed: wrong clock mode */
    }
    if ((qspi->STATUS & QSPI_STATUS_TXRXRST_Msk) != 0U)
    {
        return SPL_BUSY; /* FIFO reset in progress */
    }
    if (((qspi->CTL & QSPI_CTL_SPIEN_Msk) == 0U) &&
        ((qspi->STATUS & QSPI_STATUS_SPIENSTS_Msk) != 0U))
    {
        return SPL_BUSY; /* the last disable has not ended (SPIENSTS) */
    }
    qspi->STATUS = QSPI_EVENTS_CLEARABLE;
    qspi->CTL |= QSPI_CTL_SPIEN_Msk;
    if ((qspi->CTL & QSPI_CTL_SPIEN_Msk) == 0U)
    {
        return SPL_ERR_HW; /* not enabled */
    }
    return SPL_OK;
}

SPL_Status QSPI_Disable(QSPI_T *qspi)
{
    uint32_t ctl;

    M460_REQUIRE_OK(QSPI_Check(qspi));
    ctl = qspi->CTL;
    if (((ctl & QSPI_CTL_SPIEN_Msk) != 0U) && ((qspi->STATUS & QSPI_STATUS_BUSY_Msk) != 0U))
    {
        return SPL_BUSY; /* the word on the bus would be cut */
    }
    qspi->PDMACTL = 0U;
    qspi->CTL = ctl & ~QSPI_CTL_SPIEN_Msk;
    return ((qspi->STATUS & QSPI_STATUS_SPIENSTS_Msk) != 0U) ? SPL_BUSY : SPL_OK;
}

SPL_Status QSPI_SetLines(QSPI_T *qspi, uint32_t lines, uint32_t direction)
{
    uint32_t bits = 0U;
    uint32_t ctl;
    SPL_Status st;

    M460_REQUIRE_OK(QSPI_Check(qspi));
    if (((lines != 1U) && (lines != 2U) && (lines != 4U)) || (direction > QSPI_DIRECTION_OUT) ||
        ((lines == 1U) && (direction != QSPI_DIRECTION_OUT)))
    {
        return SPL_ERR_PARAM; /* another mode than the memory expects: both would drive */
    }
    st = QSPI_Stopped(qspi);
    if (st != SPL_OK)
    {
        return st;
    }
    if (QSPI_IsConfigured(qspi) == 0U)
    {
        return SPL_ERR_STATE; /* QSPI_Init missing or failed */
    }
    if (lines != 1U)
    {
        bits = ((lines == 4U) ? QSPI_CTL_QUADIOEN_Msk : QSPI_CTL_DUALIOEN_Msk) |
               (direction << QSPI_CTL_DATDIR_Pos);
    }
    ctl = (qspi->CTL & ~QSPI_LINE_BITS) | bits; /* never both modes at once */
    qspi->CTL = ctl;
    qspi->FIFOCTL |= QSPI_FIFO_RESETS;
    if (qspi->CTL != ctl)
    {
        qspi->CTL = 0U; /* off: QSPI_IsConfigured */
        qspi->FIFOCTL = 0U;
        qspi->PDMACTL = 0U;
        return SPL_ERR_HW; /* mode not taken: no interrupt and no request of it stays */
    }
    return SPL_OK;
}

SPL_Status QSPI_Write(QSPI_T *qspi, uint32_t data)
{
    M460_REQUIRE_OK(QSPI_Check(qspi));
    if ((qspi->CTL & QSPI_CTL_SPIEN_Msk) == 0U)
    {
        return SPL_ERR_STATE; /* disabled, also after a failed Init: the chip drops the word */
    }
    if ((qspi->STATUS & QSPI_STATUS_TXFULL_Msk) != 0U)
    {
        return SPL_BUSY; /* FIFO full */
    }
    qspi->TX = data;
    return SPL_OK;
}

SPL_Status QSPI_Read(QSPI_T *qspi, uint32_t *data)
{
    M460_REQUIRE_OK(QSPI_Check(qspi));
    SPL_REQUIRE(data != NULL, SPL_ERR_PARAM);
    if ((qspi->STATUS & QSPI_STATUS_RXEMPTY_Msk) != 0U)
    {
        return SPL_BUSY; /* FIFO empty */
    }
    *data = qspi->RX;
    return SPL_OK;
}

SPL_Status QSPI_ReadFlags(QSPI_T *qspi, uint32_t *flags)
{
    M460_REQUIRE_OK(QSPI_Check(qspi));
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    *flags = qspi->STATUS & (QSPI_EVENTS_ALL | QSPI_STATES);
    return SPL_OK;
}

SPL_Status QSPI_ClearFlags(QSPI_T *qspi, uint32_t flags)
{
    M460_REQUIRE_OK(QSPI_Check(qspi));
    if ((flags == 0U) || ((flags & ~QSPI_EVENTS_CLEARABLE) != 0U))
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    qspi->STATUS = flags; /* write-1-to-clear: direct write */
    (void)qspi->STATUS;   /* read-back: the clear has reached the register (METHOD 1.7) */
    return SPL_OK;
}

SPL_Status QSPI_SetInterrupts(QSPI_T *qspi, uint32_t events)
{
    uint32_t control = ((events & QSPI_EVENT_UNIT) != 0U) ? QSPI_CTL_UNITIEN_Msk : 0U;
    uint32_t fifo = QSPI_FifoEnables(events);

    M460_REQUIRE_OK(QSPI_Check(qspi));
    if ((events & ~QSPI_EVENTS_ALL) != 0U)
    {
        return SPL_ERR_PARAM; /* a flag without an interrupt */
    }
    if ((events != 0U) && (QSPI_IsConfigured(qspi) == 0U))
    {
        return SPL_ERR_STATE; /* QSPI_Init missing or failed; switching off is allowed */
    }
    /* A register whose enables do not change is not written: QSPI_Enable of the other context uses
     * CTL. */
    if ((qspi->FIFOCTL & QSPI_FIFO_ENABLES_ALL) != fifo)
    {
        qspi->FIFOCTL = (qspi->FIFOCTL & ~(QSPI_FIFO_ENABLES_ALL | QSPI_FIFO_RESETS)) | fifo;
    }
    if ((qspi->CTL & QSPI_CTL_UNITIEN_Msk) != control)
    {
        qspi->CTL = (qspi->CTL & ~QSPI_CTL_UNITIEN_Msk) | control;
    }
    return (((qspi->FIFOCTL & QSPI_FIFO_ENABLES_ALL) == fifo) &&
            ((qspi->CTL & QSPI_CTL_UNITIEN_Msk) == control))
               ? SPL_OK
               : SPL_ERR_HW;
}

SPL_Status QSPI_SetSelect(QSPI_T *qspi, uint32_t active)
{
    M460_REQUIRE_OK(QSPI_Check(qspi));
    if (active > 1U)
    {
        return SPL_ERR_PARAM; /* another field */
    }
    if ((active != 0U) && (QSPI_IsConfigured(qspi) == 0U))
    {
        return SPL_ERR_STATE; /* QSPI_Init missing or failed; releasing the line is allowed */
    }
    if ((qspi->STATUS & QSPI_STATUS_BUSY_Msk) != 0U)
    {
        return SPL_BUSY; /* the last word is still on the bus */
    }
    qspi->SSCTL = active;
    return SPL_OK;
}

SPL_Status QSPI_DmaConfig(QSPI_T *qspi, uint32_t requests)
{
    uint32_t old;

    M460_REQUIRE_OK(QSPI_Check(qspi));
    if ((requests & ~QSPI_DMA_BOTH) != 0U)
    {
        return SPL_ERR_PARAM; /* another function of the register */
    }
    if ((requests != QSPI_DMA_NONE) && (QSPI_IsConfigured(qspi) == 0U))
    {
        return SPL_ERR_STATE; /* QSPI_Init missing or failed */
    }
    old = qspi->PDMACTL & QSPI_DMA_BOTH;
    if (((qspi->CTL & QSPI_CTL_SLAVE_Msk) == 0U) &&
        (((old == QSPI_DMA_RX) && (requests == QSPI_DMA_BOTH)) ||
         ((old == QSPI_DMA_BOTH) && (requests == QSPI_DMA_RX))))
    {
        return SPL_ERR_STATE; /* master: RX on before TX or TX off before RX (TRM PDMACTL) */
    }
    qspi->PDMACTL = requests;
    if ((qspi->PDMACTL & QSPI_DMA_BOTH) != requests)
    {
        return SPL_ERR_HW; /* requests not taken */
    }
    return SPL_OK;
}
