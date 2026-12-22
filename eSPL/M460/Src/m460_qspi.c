/* QSPI driver, see Inc/m460_qspi.h and Docs/v0.1_QSPI_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_qspi.h"
#include "m460_priv.h"

#define QSPI_STATES                                                                                \
    (QSPI_STATE_BUSY | QSPI_STATE_SELECT_LEVEL | QSPI_STATE_RX_EMPTY | QSPI_STATE_RX_FULL |        \
     QSPI_STATE_TX_EMPTY | QSPI_STATE_TX_FULL)
#define QSPI_FIFO_RESETS (QSPI_FIFOCTL_RXRST_Msk | QSPI_FIFOCTL_TXRST_Msk)
#define QSPI_DMA_BOTH (QSPI_DMA_TX | QSPI_DMA_RX)
#define QSPI_SELECT_ENABLES_ALL                                                                    \
    (QSPI_SSCTL_SSACTIEN_Msk | QSPI_SSCTL_SSINAIEN_Msk | QSPI_SSCTL_SLVTOIEN_Msk |                 \
     QSPI_SSCTL_SLVBEIEN_Msk | QSPI_SSCTL_SLVURIEN_Msk)
#define QSPI_FIFO_ENABLES_ALL                                                                      \
    (QSPI_FIFOCTL_RXTHIEN_Msk | QSPI_FIFOCTL_TXTHIEN_Msk | QSPI_FIFOCTL_RXTOIEN_Msk |              \
     QSPI_FIFOCTL_RXOVIEN_Msk | QSPI_FIFOCTL_TXUFIEN_Msk)
/* Every bit that QSPI_SetTransfer owns: one transfer mode at a time (ERR_CL_M46X_324). */
#define QSPI_MODE_BITS                                                                             \
    (QSPI_CTL_DUALIOEN_Msk | QSPI_CTL_QUADIOEN_Msk | QSPI_CTL_DATDIR_Msk | QSPI_CTL_TWOBIT_Msk |   \
     QSPI_CTL_HALFDPX_Msk | QSPI_CTL_RXONLY_Msk | QSPI_CTL_TXDTREN_Msk)
#define QSPI_TRANSFER_MODES 7U /* FULL_DUPLEX .. QUAD */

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

/* Fields that only a slave uses are 0 in a master: they would have no effect. */
static uint32_t QSPI_RoleValid(const QSPI_InitTypeDef *cfg)
{
    uint32_t valid = 0U;

    if (cfg->role == QSPI_ROLE_MASTER)
    {
        valid = ((cfg->select < QSPI_SELECT_NONE) && (cfg->slaveTimeout == 0U) &&
                 (cfg->slaveTimeoutReset == 0U) && (cfg->underflowLevel == 0U) &&
                 (cfg->keepPartialWord == 0U))
                    ? 1U
                    : 0U;
    }
    else if (cfg->role == QSPI_ROLE_SLAVE)
    {
        /* a divided kernel clock samples the bus too slowly (D-SPI-2) */
        valid = ((cfg->clockDivider == 1U) &&
                 ((cfg->select <= QSPI_SELECT_ACTIVE_HIGH) || (cfg->select == QSPI_SELECT_NONE)) &&
                 (cfg->slaveTimeout <= QSPI_SLAVE_TIMEOUT_MAX) && (cfg->slaveTimeoutReset <= 1U) &&
                 (cfg->underflowLevel <= 1U) && (cfg->keepPartialWord <= 1U))
                    ? 1U
                    : 0U;
    }
    else
    {
        valid = 0U;
    }
    return valid;
}

static uint32_t QSPI_ConfigValid(const QSPI_InitTypeDef *cfg)
{
    uint32_t valid =
        ((cfg->clockMode <= QSPI_CLOCK_MODE_3) && (cfg->dataBits >= 8U) && (cfg->dataBits <= 32U) &&
         (cfg->clockDivider != 0U) && (cfg->clockDivider <= QSPI_CLOCK_DIVIDER_MAX) &&
         (cfg->suspendClocks <= 15U) && (cfg->rxThreshold < QSPI_FIFO_LEVELS) &&
         (cfg->txThreshold < QSPI_FIFO_LEVELS) && ((cfg->interrupts & ~QSPI_EVENTS_ALL) == 0U) &&
         (cfg->order <= QSPI_ORDER_LSB_FIRST) && (cfg->byteReorder <= 1U))
            ? 1U
            : 0U;

    /* byte reorder: 16, 24 or 32 bits, MSB first (TRM 6.28.5 Byte Reorder) */
    if ((cfg->byteReorder != 0U) && (((cfg->dataBits % 8U) != 0U) || (cfg->dataBits == 8U) ||
                                     (cfg->order != QSPI_ORDER_MSB_FIRST)))
    {
        valid = 0U;
    }
    return (valid != 0U) ? QSPI_RoleValid(cfg) : 0U;
}

/* CLKPOL = CPOL; data changes on the edge that does not sample. */
static uint32_t QSPI_ClockModeBits(uint32_t mode)
{
    uint32_t bits = (mode >= QSPI_CLOCK_MODE_2) ? QSPI_CTL_CLKPOL_Msk : 0U;

    return bits |
           (((mode == QSPI_CLOCK_MODE_0) || (mode == QSPI_CLOCK_MODE_3)) ? QSPI_CTL_TXNEG_Msk
                                                                         : QSPI_CTL_RXNEG_Msk);
}

static uint32_t QSPI_SelectBits(uint32_t select)
{
    uint32_t bits;

    if (select == QSPI_SELECT_NONE)
    {
        bits = QSPI_SSCTL_SLV3WIRE_Msk;
    }
    else
    {
        bits = ((select & 1U) != 0U) ? QSPI_SSCTL_SSACTPOL_Msk : 0U;
        if (select >= QSPI_SELECT_AUTO_LOW)
        {
            bits |= QSPI_SSCTL_AUTOSS_Msk | QSPI_SSCTL_SS_Msk;
        }
    }
    return bits;
}

/* The interrupt enables lie in three registers. */
static uint32_t QSPI_CtlEnables(uint32_t events)
{
    return ((events & QSPI_EVENT_UNIT) != 0U) ? QSPI_CTL_UNITIEN_Msk : 0U;
}

static uint32_t QSPI_SelectEnables(uint32_t events)
{
    uint32_t bits = 0U;

    bits |= ((events & QSPI_EVENT_SELECT_ACTIVE) != 0U) ? QSPI_SSCTL_SSACTIEN_Msk : 0U;
    bits |= ((events & QSPI_EVENT_SELECT_INACTIVE) != 0U) ? QSPI_SSCTL_SSINAIEN_Msk : 0U;
    bits |= ((events & QSPI_EVENT_SLAVE_TIMEOUT) != 0U) ? QSPI_SSCTL_SLVTOIEN_Msk : 0U;
    bits |= ((events & QSPI_EVENT_BIT_COUNT) != 0U) ? QSPI_SSCTL_SLVBEIEN_Msk : 0U;
    bits |= ((events & QSPI_EVENT_UNDERRUN) != 0U) ? QSPI_SSCTL_SLVURIEN_Msk : 0U;
    return bits;
}

static uint32_t QSPI_FifoEnables(uint32_t events)
{
    uint32_t bits = 0U;

    bits |= ((events & QSPI_EVENT_RX_THRESHOLD) != 0U) ? QSPI_FIFOCTL_RXTHIEN_Msk : 0U;
    bits |= ((events & QSPI_EVENT_TX_THRESHOLD) != 0U) ? QSPI_FIFOCTL_TXTHIEN_Msk : 0U;
    bits |= ((events & QSPI_EVENT_RX_TIMEOUT) != 0U) ? QSPI_FIFOCTL_RXTOIEN_Msk : 0U;
    bits |= ((events & QSPI_EVENT_RX_OVERRUN) != 0U) ? QSPI_FIFOCTL_RXOVIEN_Msk : 0U;
    bits |= ((events & QSPI_EVENT_TX_UNDERFLOW) != 0U) ? QSPI_FIFOCTL_TXUFIEN_Msk : 0U;
    return bits;
}

/* QSPI_Init always sets one of the two edge bits; a failed QSPI_Init leaves none. */
static uint32_t QSPI_IsConfigured(const QSPI_T *qspi)
{
    return ((qspi->CTL & (QSPI_CTL_RXNEG_Msk | QSPI_CTL_TXNEG_Msk)) != 0U) ? 1U : 0U;
}

/* 1: the master may go on. A slave with a select line: the line is active (SSLINE equals SSACTPOL,
 * TRM STATUS). A 3-wire slave has no select: its BUSY flag (TRM STATUS.BUSY, board HW-090). */
static uint32_t QSPI_SlaveSelected(const QSPI_T *qspi)
{
    uint32_t ssctl = qspi->SSCTL;
    uint32_t status = qspi->STATUS;
    uint32_t line = ((status & QSPI_STATUS_SSLINE_Msk) != 0U) ? 1U : 0U;
    uint32_t high = ((ssctl & QSPI_SSCTL_SSACTPOL_Msk) != 0U) ? 1U : 0U;

    if ((ssctl & QSPI_SSCTL_SLV3WIRE_Msk) != 0U)
    {
        return ((status & QSPI_STATUS_BUSY_Msk) != 0U) ? 1U : 0U;
    }
    return (line == high) ? 1U : 0U;
}

/* 1: mode and direction fit together (header, QSPI_TRANSFER_*). */
static uint32_t QSPI_TransferValid(uint32_t transfer, uint32_t direction)
{
    static const uint8_t directions[QSPI_TRANSFER_MODES] = {
        2U, /* FULL_DUPLEX: OUT */
        1U, /* RX_ONLY: IN */
        3U, /* HALF_DUPLEX: both */
        2U, /* TWO_BIT: OUT */
        1U, /* TWO_BIT_RX_ONLY: IN */
        3U, /* DUAL: both */
        3U, /* QUAD: both */
    };
    uint32_t mode = transfer & ~QSPI_TRANSFER_TX_DTR;
    uint32_t valid;

    if ((mode >= QSPI_TRANSFER_MODES) || (direction > QSPI_DIRECTION_OUT))
    {
        return 0U;
    }
    valid = (((uint32_t)directions[mode] >> direction) & 1U);
    if ((transfer & QSPI_TRANSFER_TX_DTR) != 0U)
    {
        /* TRM 6.28.5: master transmit only; RX data are no data */
        valid = ((mode == QSPI_TRANSFER_FULL_DUPLEX) || (mode == QSPI_TRANSFER_DUAL) ||
                 (mode == QSPI_TRANSFER_QUAD))
                    ? valid
                    : 0U;
        valid = (direction == QSPI_DIRECTION_OUT) ? valid : 0U;
    }
    return valid;
}

/* 1: the mode fits the configuration of QSPI_Init (TRM 6.28.5, CTL notes). */
static uint32_t QSPI_TransferAllowed(const QSPI_T *qspi, uint32_t ctl, uint32_t transfer)
{
    uint32_t mode = transfer & ~QSPI_TRANSFER_TX_DTR;
    uint32_t width = (ctl & QSPI_CTL_DWIDTH_Msk) >> QSPI_CTL_DWIDTH_Pos; /* 0: 32 bits */
    uint32_t slave = ctl & QSPI_CTL_SLAVE_Msk;
    uint32_t allowed = 1U;

    if ((mode == QSPI_TRANSFER_RX_ONLY) || (mode == QSPI_TRANSFER_TWO_BIT_RX_ONLY))
    {
        allowed = (slave == 0U) ? 1U : 0U; /* master only */
    }
    if ((mode == QSPI_TRANSFER_DUAL) || (mode == QSPI_TRANSFER_QUAD))
    {
        if (((width % 8U) != 0U) || ((ctl & QSPI_CTL_REORDER_Msk) != 0U) ||
            ((qspi->SSCTL & QSPI_SSCTL_SLV3WIRE_Msk) != 0U))
        {
            allowed = 0U;
        }
    }
    if ((transfer & QSPI_TRANSFER_TX_DTR) != 0U)
    {
        if ((slave != 0U) || ((ctl & QSPI_CTL_SUSPITV_Msk) != 0U) ||
            (((ctl >> QSPI_CTL_CLKPOL_Pos) & 1U) != ((ctl >> QSPI_CTL_TXNEG_Pos) & 1U)))
        {
            allowed = 0U;
        }
    }
    return allowed;
}

static uint32_t QSPI_TransferBits(uint32_t transfer, uint32_t direction)
{
    static const uint32_t modeBits[QSPI_TRANSFER_MODES] = {
        0U,
        QSPI_CTL_RXONLY_Msk,
        QSPI_CTL_HALFDPX_Msk,
        QSPI_CTL_TWOBIT_Msk,
        QSPI_CTL_TWOBIT_Msk | QSPI_CTL_RXONLY_Msk,
        QSPI_CTL_DUALIOEN_Msk,
        QSPI_CTL_QUADIOEN_Msk,
    };
    uint32_t mode = transfer & ~QSPI_TRANSFER_TX_DTR;
    uint32_t bits = modeBits[mode];

    if ((mode == QSPI_TRANSFER_HALF_DUPLEX) || (mode == QSPI_TRANSFER_DUAL) ||
        (mode == QSPI_TRANSFER_QUAD))
    {
        bits |= direction << QSPI_CTL_DATDIR_Pos;
    }
    if ((transfer & QSPI_TRANSFER_TX_DTR) != 0U)
    {
        bits |= QSPI_CTL_TXDTREN_Msk;
    }
    return bits;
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
    cfg->role = QSPI_ROLE_MASTER;
    cfg->order = QSPI_ORDER_MSB_FIRST;
    cfg->select = QSPI_SELECT_ACTIVE_LOW;
    cfg->byteReorder = 0U;
    cfg->slaveTimeout = 0U;
    cfg->slaveTimeoutReset = 0U;
    cfg->underflowLevel = 0U;
    cfg->keepPartialWord = 0U;
    return SPL_OK;
}

SPL_Status QSPI_Init(QSPI_T *qspi, const QSPI_InitTypeDef *cfg)
{
    uint32_t ctl;
    uint32_t ssctl;
    uint32_t fifo;
    SPL_Status st;

    M460_REQUIRE_OK(QSPI_Check(qspi));
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    if (QSPI_ConfigValid(cfg) == 0U)
    {
        return SPL_ERR_PARAM; /* would spill into other fields, or a mode the role cannot have */
    }
    st = QSPI_Stopped(qspi);
    if (st != SPL_OK)
    {
        return st;
    }
    if ((qspi->STATUS & QSPI_STATUS_BUSY_Msk) != 0U)
    {
        return SPL_ERR_STATE; /* slave logic left inside a cut word (HW-088): module reset */
    }
    ctl = QSPI_ClockModeBits(cfg->clockMode) | (cfg->suspendClocks << QSPI_CTL_SUSPITV_Pos) |
          ((cfg->dataBits << QSPI_CTL_DWIDTH_Pos) & QSPI_CTL_DWIDTH_Msk) |
          (cfg->order << QSPI_CTL_LSB_Pos) | (cfg->role << QSPI_CTL_SLAVE_Pos) |
          (cfg->byteReorder << QSPI_CTL_REORDER_Pos) | QSPI_CtlEnables(cfg->interrupts);
    ssctl = QSPI_SelectBits(cfg->select) | QSPI_SelectEnables(cfg->interrupts) |
            (cfg->slaveTimeout << QSPI_SSCTL_SLVTOCNT_Pos) |
            (cfg->slaveTimeoutReset << QSPI_SSCTL_SLVTORST_Pos);
    fifo = (cfg->rxThreshold << QSPI_FIFOCTL_RXTH_Pos) |
           (cfg->txThreshold << QSPI_FIFOCTL_TXTH_Pos) | QSPI_FifoEnables(cfg->interrupts) |
           (cfg->underflowLevel << QSPI_FIFOCTL_TXUFPOL_Pos) |
           (cfg->keepPartialWord << QSPI_FIFOCTL_SLVBERX_Pos);
    qspi->PDMACTL = 0U;
    qspi->CLKDIV = cfg->clockDivider - 1U;
    qspi->STATUS = QSPI_EVENTS_CLEARABLE; /* old events, before the interrupt enables */
    qspi->SSCTL = ssctl;
    qspi->CTL = ctl;
    qspi->FIFOCTL = fifo | QSPI_FIFO_RESETS;
    if ((qspi->CLKDIV != (cfg->clockDivider - 1U)) || (qspi->SSCTL != ssctl) ||
        (qspi->CTL != ctl) || ((qspi->FIFOCTL & ~QSPI_FIFO_RESETS) != fifo))
    {
        qspi->CTL = 0U;                                /* off: QSPI_IsConfigured */
        qspi->SSCTL = ssctl & QSPI_SSCTL_SSACTPOL_Msk; /* inactive: an active high line stays low */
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
    if ((qspi->CTL & QSPI_CTL_SPIEN_Msk) != 0U)
    {
        return SPL_OK; /* already on: the flags of the running transfer stay */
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
    if ((qspi->PDMACTL & QSPI_DMA_BOTH) != 0U)
    {
        return SPL_ERR_STATE; /* PDMA on: its transfer would be cut (QSPI_DmaConfig first) */
    }
    ctl = qspi->CTL;
    if ((ctl & QSPI_CTL_SPIEN_Msk) != 0U)
    {
        /* a receive-only master is not busy once its receive FIFO is full (HW-087) */
        if (((ctl & QSPI_CTL_SLAVE_Msk) == 0U) && ((qspi->STATUS & QSPI_STATUS_BUSY_Msk) != 0U))
        {
            return SPL_BUSY; /* the word on the bus would be cut */
        }
        if (((ctl & QSPI_CTL_SLAVE_Msk) != 0U) && (QSPI_SlaveSelected(qspi) != 0U))
        {
            return SPL_BUSY; /* the master may go on: a cut word keeps the logic busy (HW-088) */
        }
    }
    qspi->CTL = ctl & ~QSPI_CTL_SPIEN_Msk;
    if ((qspi->STATUS & QSPI_STATUS_SPIENSTS_Msk) != 0U)
    {
        return SPL_BUSY;
    }
    /* BUSY needs SPIEN (TRM STATUS.BUSY); a slave cut inside a word keeps it (HW-088) */
    return ((qspi->STATUS & QSPI_STATUS_BUSY_Msk) != 0U) ? SPL_ERR_HW : SPL_OK;
}

SPL_Status QSPI_ResetFifo(QSPI_T *qspi)
{
    SPL_Status st;

    M460_REQUIRE_OK(QSPI_Check(qspi));
    st = QSPI_Stopped(qspi);
    if (st != SPL_OK)
    {
        return st; /* enabled: FIFOCTL must not change (TRM CTL.SPIEN note) */
    }
    if (QSPI_IsConfigured(qspi) == 0U)
    {
        return SPL_ERR_STATE; /* QSPI_Init missing or failed */
    }
    qspi->FIFOCTL |= QSPI_FIFO_RESETS;
    return SPL_OK;
}

SPL_Status QSPI_SetTransfer(QSPI_T *qspi, uint32_t transfer, uint32_t direction)
{
    uint32_t ctl;
    SPL_Status st;

    M460_REQUIRE_OK(QSPI_Check(qspi));
    if (QSPI_TransferValid(transfer, direction) == 0U)
    {
        return SPL_ERR_PARAM; /* another mode than the device expects: both would drive */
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
    ctl = qspi->CTL;
    if (QSPI_TransferAllowed(qspi, ctl, transfer) == 0U)
    {
        return SPL_ERR_STATE; /* the TRM excludes the mode with this configuration */
    }
    ctl = (ctl & ~QSPI_MODE_BITS) | QSPI_TransferBits(transfer, direction); /* one mode only */
    qspi->CTL = ctl;
    qspi->FIFOCTL |= QSPI_FIFO_RESETS;
    if (qspi->CTL != ctl)
    {
        qspi->CTL = 0U; /* off: QSPI_IsConfigured */
        qspi->FIFOCTL = 0U;
        qspi->PDMACTL = 0U;
        qspi->SSCTL &= ~QSPI_SELECT_ENABLES_ALL;
        return SPL_ERR_HW; /* mode not taken: no interrupt and no request of it stays */
    }
    return SPL_OK;
}

SPL_Status QSPI_SetLines(QSPI_T *qspi, uint32_t lines, uint32_t direction)
{
    uint32_t transfer;

    if (lines == 1U)
    {
        transfer = QSPI_TRANSFER_FULL_DUPLEX;
    }
    else if (lines == 2U)
    {
        transfer = QSPI_TRANSFER_DUAL;
    }
    else if (lines == 4U)
    {
        transfer = QSPI_TRANSFER_QUAD;
    }
    else
    {
        M460_REQUIRE_OK(QSPI_Check(qspi));
        return SPL_ERR_PARAM; /* no such mode */
    }
    return QSPI_SetTransfer(qspi, transfer, direction);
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

SPL_Status QSPI_ReadPartialBits(QSPI_T *qspi, uint32_t *bits)
{
    M460_REQUIRE_OK(QSPI_Check(qspi));
    SPL_REQUIRE(bits != NULL, SPL_ERR_PARAM);
    *bits = (qspi->STATUS2 & QSPI_STATUS2_SLVBENUM_Msk) >> QSPI_STATUS2_SLVBENUM_Pos;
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
    uint32_t control = QSPI_CtlEnables(events);
    uint32_t select = QSPI_SelectEnables(events);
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
    /* A register whose enables do not change is not written: QSPI_SetSelect and QSPI_Enable of the
     * other context use two of them. */
    if ((qspi->FIFOCTL & QSPI_FIFO_ENABLES_ALL) != fifo)
    {
        qspi->FIFOCTL = (qspi->FIFOCTL & ~(QSPI_FIFO_ENABLES_ALL | QSPI_FIFO_RESETS)) | fifo;
    }
    if ((qspi->SSCTL & QSPI_SELECT_ENABLES_ALL) != select)
    {
        qspi->SSCTL = (qspi->SSCTL & ~QSPI_SELECT_ENABLES_ALL) | select;
    }
    if ((qspi->CTL & QSPI_CTL_UNITIEN_Msk) != control)
    {
        qspi->CTL = (qspi->CTL & ~QSPI_CTL_UNITIEN_Msk) | control;
    }
    return (((qspi->FIFOCTL & QSPI_FIFO_ENABLES_ALL) == fifo) &&
            ((qspi->SSCTL & QSPI_SELECT_ENABLES_ALL) == select) &&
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
    if (((qspi->CTL & QSPI_CTL_SLAVE_Msk) != 0U) || ((qspi->SSCTL & QSPI_SSCTL_AUTOSS_Msk) != 0U))
    {
        return SPL_ERR_STATE; /* the line is not under program control */
    }
    if ((qspi->STATUS & QSPI_STATUS_BUSY_Msk) != 0U)
    {
        return SPL_BUSY; /* the last word is still on the bus */
    }
    if (active != 0U)
    {
        qspi->SSCTL |= QSPI_SSCTL_SS_Msk;
    }
    else
    {
        qspi->SSCTL &= ~QSPI_SSCTL_SS_Msk;
    }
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
