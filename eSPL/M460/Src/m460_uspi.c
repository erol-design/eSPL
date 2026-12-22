/* USCI0 as SPI, see Inc/m460_uspi.h and Docs/v0.1_USPI_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_uspi.h"
#include "m460_priv.h"

#define USPI_PROTOCOL 1U
#define USPI_STATUS_SHIFT 20U /* place of USPI_BUFSTS in the flags */
#define USPI_BUFFERS_RESET (USPI_BUFCTL_TXRST_Msk | USPI_BUFCTL_RXRST_Msk)
#define USPI_HALF_DUPLEX ((uint32_t)4U << USPI_PROTCTL_TSMSEL_Pos)
#define USPI_LINE_FLAGS (USPI_FLAGS_CLEARABLE & 0x3FFU)
#define USPI_BUFFER_FLAGS ((USPI_FLAG_RX_OVERFLOW | USPI_FLAG_TX_UNDERFLOW) >> USPI_STATUS_SHIFT)
#define USPI_TRANSFER_EVENTS                                                                       \
    (USPI_FLAG_TX_START | USPI_FLAG_TX_END | USPI_FLAG_RX_START | USPI_FLAG_RX_END)

/* Instance and module clock. Pure. */
static SPL_Status USPI_Check(const USPI_T *uspi)
{
    if (uspi == USPI0)
    {
        return ((CLK->APBCLK1 & CLK_APBCLK1_USCI0CKEN_Msk) != 0U) ? SPL_OK : SPL_ERR_STATE;
    }
    return SPL_ERR_PARAM;
}

/* Events that need a select line: without one the chip raises none of them (HW-072). */
#define USPI_EVENTS_SELECT                                                                         \
    (USPI_FLAG_BIT_COUNT | USPI_FLAG_SELECT_INACTIVE | USPI_FLAG_SELECT_ACTIVE)

static uint32_t USPI_IsValid(const USPI_InitTypeDef *cfg)
{
    if ((cfg->role > USPI_ROLE_SLAVE) || (cfg->clockMode > USPI_CLOCK_MODE_3) ||
        (cfg->order > USPI_ORDER_LSB_FIRST) || (cfg->oneLine > 1U))
    {
        return 0U;
    }
    if ((cfg->dataBits < 4U) || (cfg->dataBits > 16U) ||
        ((cfg->interrupts & ~USPI_EVENTS_ALL) != 0U))
    {
        return 0U;
    }
    if (cfg->role == USPI_ROLE_SLAVE)
    {
        if ((cfg->select == USPI_SELECT_NONE) && ((cfg->interrupts & USPI_EVENTS_SELECT) != 0U))
        {
            return 0U; /* would never come */
        }
        return ((cfg->select <= USPI_SELECT_ACTIVE_HIGH) || (cfg->select == USPI_SELECT_NONE)) ? 1U
                                                                                               : 0U;
    }
    if ((cfg->interrupts & USPI_EVENTS_SLAVE) != 0U)
    {
        return 0U; /* would never come */
    }
    return ((cfg->select <= USPI_SELECT_AUTO_HIGH) && (cfg->suspendClocks <= 15U) &&
            (cfg->clockDivider >= 2U) && (cfg->clockDivider <= USPI_CLOCK_DIVIDER_MAX) &&
            ((cfg->clockDivider % 2U) == 0U))
               ? 1U
               : 0U;
}

static void USPI_WriteInterrupts(USPI_T *uspi, uint32_t events)
{
    uint32_t protocol = 0U;
    uint32_t buffers = 0U;

    if ((events & USPI_FLAG_SELECT_INACTIVE) != 0U)
    {
        protocol |= USPI_PROTIEN_SSINAIEN_Msk;
    }
    if ((events & USPI_FLAG_SELECT_ACTIVE) != 0U)
    {
        protocol |= USPI_PROTIEN_SSACTIEN_Msk;
    }
    if ((events & USPI_FLAG_BIT_COUNT) != 0U)
    {
        protocol |= USPI_PROTIEN_SLVBEIEN_Msk;
    }
    if ((events & USPI_FLAG_RX_OVERFLOW) != 0U)
    {
        buffers |= USPI_BUFCTL_RXOVIEN_Msk;
    }
    if ((events & USPI_FLAG_TX_UNDERFLOW) != 0U)
    {
        buffers |= USPI_BUFCTL_TXUDRIEN_Msk;
    }
    uspi->INTEN = events & USPI_TRANSFER_EVENTS;
    uspi->PROTIEN = protocol;
    uspi->BUFCTL = buffers;
}

SPL_Status USPI_StructInit(USPI_InitTypeDef *cfg)
{
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    cfg->role = USPI_ROLE_MASTER;
    cfg->clockMode = USPI_CLOCK_MODE_0;
    cfg->dataBits = 8U;
    cfg->order = USPI_ORDER_MSB_FIRST;
    cfg->select = USPI_SELECT_ACTIVE_LOW;
    cfg->oneLine = 0U;
    cfg->clockDivider = USPI_CLOCK_DIVIDER_MAX;
    cfg->suspendClocks = 3U;
    cfg->interrupts = 0U;
    return SPL_OK;
}

SPL_Status USPI_CalcDivider(uint32_t pclkHz, uint32_t maxHz, uint32_t *divider)
{
    uint64_t steps;

    SPL_REQUIRE(divider != NULL, SPL_ERR_PARAM);
    if ((pclkHz == 0U) || (maxHz == 0U))
    {
        return SPL_ERR_PARAM;
    }
    steps = ((uint64_t)pclkHz + (2U * (uint64_t)maxHz) - 1U) / (2U * (uint64_t)maxHz); /* up */
    if (steps > (USPI_CLOCK_DIVIDER_MAX / 2U))
    {
        return SPL_ERR_PARAM; /* the slowest clock is still too fast */
    }
    *divider = 2U * (uint32_t)steps;
    return SPL_OK;
}

SPL_Status USPI_Init(USPI_T *uspi, const USPI_InitTypeDef *cfg)
{
    uint32_t clock = 0U;
    uint32_t input = 0U;
    uint32_t line;
    uint32_t control;

    M460_REQUIRE_OK(USPI_Check(uspi));
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    if (USPI_IsValid(cfg) == 0U)
    {
        return SPL_ERR_PARAM; /* a field would spill over, or the roles do not fit */
    }
    if (uspi->CTL != 0U)
    {
        return SPL_ERR_STATE; /* in use: the owner would lose its protocol */
    }

    line = ((cfg->dataBits % 16U) << USPI_LINECTL_DWIDTH_Pos) | cfg->order;
    control = USPI_PROTCTL_PROTEN_Msk | (cfg->clockMode << USPI_PROTCTL_SCLKMODE_Pos) | cfg->role;
    if (cfg->oneLine != 0U)
    {
        control |= USPI_HALF_DUPLEX;
    }
    if (cfg->role == USPI_ROLE_MASTER)
    {
        clock = ((cfg->clockDivider / 2U) - 1U) << USPI_BRGEN_CLKDIV_Pos;
        control |= cfg->suspendClocks << USPI_PROTCTL_SUSPITV_Pos;
        if (cfg->select >= USPI_SELECT_AUTO_LOW)
        {
            control |= USPI_PROTCTL_AUTOSS_Msk;
        }
        if ((cfg->select % 2U) == 0U)
        {
            line |= USPI_LINECTL_CTLOINV_Msk;
        }
    }
    else if (cfg->select == USPI_SELECT_NONE)
    {
        control |= USPI_PROTCTL_SLV3WIRE_Msk;
    }
    else if (cfg->select == USPI_SELECT_ACTIVE_LOW)
    {
        input = USPI_CTLIN0_ININV_Msk;
    }
    else
    {
        /* slave, select active high: no inversion */
    }

    uspi->CTL = USPI_PROTOCOL;
    USPI_WriteInterrupts(uspi, 0U);
    uspi->PROTCTL = 0U;
    uspi->PDMACTL = 0U;
    uspi->WKCTL = 0U;
    uspi->BRGEN = clock;
    uspi->DATIN0 = 0U;
    uspi->CTLIN0 = input;
    uspi->CLKIN = 0U;
    uspi->LINECTL = line;
    uspi->PROTCTL = control & ~USPI_PROTCTL_PROTEN_Msk; /* clock at its idle level first */
    uspi->BUFCTL = USPI_BUFFERS_RESET;                  /* trigger bits: direct write */
    uspi->PROTCTL = control;
    if ((uspi->CTL != USPI_PROTOCOL) || (uspi->BRGEN != clock) || (uspi->CTLIN0 != input) ||
        (uspi->LINECTL != line) || (uspi->PROTCTL != control))
    {
        uspi->PROTCTL = 0U;
        uspi->CTL = 0U;
        return SPL_ERR_HW;
    }
    uspi->PROTSTS = USPI_LINE_FLAGS;  /* write-1-to-clear */
    uspi->BUFSTS = USPI_BUFFER_FLAGS; /* write-1-to-clear */
    USPI_WriteInterrupts(uspi, cfg->interrupts);
    return SPL_OK;
}

SPL_Status USPI_Disable(USPI_T *uspi)
{
    M460_REQUIRE_OK(USPI_Check(uspi));
    if (uspi->CTL == USPI_PROTOCOL)
    {
        if (((uspi->PROTCTL & USPI_PROTCTL_SLAVE_Msk) == 0U) &&
            ((uspi->PROTSTS & USPI_PROTSTS_BUSY_Msk) != 0U))
        {
            return SPL_BUSY; /* the word would be cut */
        }
    }
    else if (uspi->CTL != 0U)
    {
        return SPL_ERR_STATE; /* another protocol owns USCI0 */
    }
    else
    {
        /* already off: the writes below do no harm */
    }
    USPI_WriteInterrupts(uspi, 0U);
    uspi->PDMACTL = 0U;
    uspi->PROTCTL = 0U;
    uspi->CTL = 0U;
    (void)uspi->CTL; /* the write is out before the caller switches the clock off */
    return SPL_OK;
}

SPL_Status USPI_SetSelect(USPI_T *uspi, uint32_t active)
{
    M460_REQUIRE_OK(USPI_Check(uspi));
    if (uspi->CTL != USPI_PROTOCOL)
    {
        return SPL_ERR_STATE; /* no good USPI_Init, or another protocol */
    }
    if (active > 1U)
    {
        return SPL_ERR_PARAM;
    }
    if ((uspi->PROTCTL & (USPI_PROTCTL_SLAVE_Msk | USPI_PROTCTL_AUTOSS_Msk)) != 0U)
    {
        return SPL_ERR_STATE; /* the bit has no effect there */
    }
    if ((uspi->PROTSTS & USPI_PROTSTS_BUSY_Msk) != 0U)
    {
        return SPL_BUSY; /* the word would lose its select */
    }
    uspi->PROTCTL = (uspi->PROTCTL & ~USPI_PROTCTL_SS_Msk) | (active << USPI_PROTCTL_SS_Pos);
    return SPL_OK;
}

SPL_Status USPI_TryWrite(USPI_T *uspi, uint32_t data)
{
    M460_REQUIRE_OK(USPI_Check(uspi));
    if (uspi->CTL != USPI_PROTOCOL)
    {
        return SPL_ERR_STATE; /* no good USPI_Init, or another protocol */
    }
    if (data > USPI_TXDAT_TXDAT_Msk)
    {
        return SPL_ERR_PARAM; /* bit 16 is the direction of the line */
    }
    if ((uspi->BUFSTS & USPI_BUFSTS_TXFULL_Msk) != 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    uspi->TXDAT = data;
    return SPL_OK;
}

SPL_Status USPI_TryRequest(USPI_T *uspi)
{
    M460_REQUIRE_OK(USPI_Check(uspi));
    if (uspi->CTL != USPI_PROTOCOL)
    {
        return SPL_ERR_STATE; /* no good USPI_Init, or another protocol */
    }
    if ((uspi->PROTCTL & USPI_HALF_DUPLEX) == 0U)
    {
        return SPL_ERR_STATE; /* full duplex: USPI_TryWrite */
    }
    if ((uspi->BUFSTS & USPI_BUFSTS_TXFULL_Msk) != 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    uspi->TXDAT = USPI_TXDAT_PORTDIR_Msk;
    return SPL_OK;
}

SPL_Status USPI_TryRead(USPI_T *uspi, uint32_t *data)
{
    M460_REQUIRE_OK(USPI_Check(uspi));
    if (uspi->CTL != USPI_PROTOCOL)
    {
        return SPL_ERR_STATE; /* the registers belong to nobody or to another protocol */
    }
    SPL_REQUIRE(data != NULL, SPL_ERR_PARAM);
    if ((uspi->BUFSTS & USPI_BUFSTS_RXEMPTY_Msk) != 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    *data = uspi->RXDAT; /* takes the word */
    return SPL_OK;
}

SPL_Status USPI_ReadStatus(USPI_T *uspi, uint32_t *flags)
{
    M460_REQUIRE_OK(USPI_Check(uspi));
    if (uspi->CTL != USPI_PROTOCOL)
    {
        return SPL_ERR_STATE; /* the registers belong to nobody or to another protocol */
    }
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    *flags = uspi->PROTSTS | (uspi->BUFSTS << USPI_STATUS_SHIFT);
    return SPL_OK;
}

SPL_Status USPI_ClearFlags(USPI_T *uspi, uint32_t flags)
{
    M460_REQUIRE_OK(USPI_Check(uspi));
    if (uspi->CTL != USPI_PROTOCOL)
    {
        return SPL_ERR_STATE; /* the registers belong to nobody or to another protocol */
    }
    if (flags == 0U)
    {
        return SPL_ERR_PARAM; /* nothing would happen */
    }
    if ((flags & ~USPI_FLAGS_CLEARABLE) != 0U)
    {
        return SPL_ERR_PARAM; /* a level, or a reserved bit */
    }
    uspi->PROTSTS = flags & USPI_LINE_FLAGS;   /* write-1-to-clear: direct write */
    uspi->BUFSTS = flags >> USPI_STATUS_SHIFT; /* write-1-to-clear: direct write */
    (void)uspi->BUFSTS;                        /* read-back (METHOD 1.7) */
    return SPL_OK;
}

SPL_Status USPI_SetInterrupts(USPI_T *uspi, uint32_t events)
{
    M460_REQUIRE_OK(USPI_Check(uspi));
    if (uspi->CTL != USPI_PROTOCOL)
    {
        return SPL_ERR_STATE; /* no good USPI_Init, or another protocol */
    }
    if ((events & ~USPI_EVENTS_ALL) != 0U)
    {
        return SPL_ERR_PARAM; /* a flag without an interrupt */
    }
    if (((events & USPI_EVENTS_SLAVE) != 0U) && ((uspi->PROTCTL & USPI_PROTCTL_SLAVE_Msk) == 0U))
    {
        return SPL_ERR_STATE; /* a master never gets them */
    }
    if (((events & USPI_EVENTS_SELECT) != 0U) &&
        ((uspi->PROTCTL & USPI_PROTCTL_SLV3WIRE_Msk) != 0U))
    {
        return SPL_ERR_STATE; /* nor a slave without a select line */
    }
    USPI_WriteInterrupts(uspi, events);
    return SPL_OK;
}

SPL_Status USPI_DmaConfig(USPI_T *uspi, uint32_t requests)
{
    M460_REQUIRE_OK(USPI_Check(uspi));
    if (uspi->CTL != USPI_PROTOCOL)
    {
        return SPL_ERR_STATE; /* no good USPI_Init, or another protocol */
    }
    if ((requests & ~(USPI_DMA_TX | USPI_DMA_RX)) != 0U)
    {
        return SPL_ERR_PARAM; /* another function of USPI_PDMACTL */
    }
    uspi->PDMACTL = (requests != 0U) ? (requests | USPI_PDMACTL_PDMAEN_Msk) : 0U;
    return SPL_OK;
}
