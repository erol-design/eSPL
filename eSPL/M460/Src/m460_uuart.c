/* USCI0 as UART, see Inc/m460_uuart.h and Docs/v0.1_UUART_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_uuart.h"
#include "m460_priv.h"

#define UUART_PROTOCOL 2U
#define UUART_DIVIDER_MAX 1024U /* CLKDIV + 1 */
#define UUART_SAMPLES_MIN 6U    /* DSCNT + 1 */
#define UUART_SAMPLES_MAX 16U   /* DSCNT + 1 */
#define UUART_STATUS_SHIFT 20U  /* place of UUART_BUFSTS in the flags */
#define UUART_FALLING_EDGE 2U   /* start bit detection */
#define UUART_BUFFERS_RESET (UUART_BUFCTL_TXRST_Msk | UUART_BUFCTL_RXRST_Msk)
#define UUART_WORD_ERRORS 0xE000U /* break, framing, parity of the word in UUART_RXDAT */
#define UUART_LINE_FLAGS (UUART_FLAGS_CLEARABLE & 0xFFU)
#define UUART_TRANSFER_EVENTS                                                                      \
    (UUART_FLAG_TX_START | UUART_FLAG_TX_END | UUART_FLAG_RX_START | UUART_FLAG_RX_END)

/* Instance and module clock. Pure. */
static SPL_Status UUART_Check(const UUART_T *uuart)
{
    if (uuart == UUART0)
    {
        return ((CLK->APBCLK1 & CLK_APBCLK1_USCI0CKEN_Msk) != 0U) ? SPL_OK : SPL_ERR_STATE;
    }
    return SPL_ERR_PARAM;
}

/* Value of UUART_BRGEN for the request, 0 when it cannot be met within 1 %. The error is taken
 * against the requested rate, as in UART: |clockHz / ratio - baud| / baud = |clockHz - produced| /
 * produced with produced = baud * ratio. Every pre-divider, sample count and the two dividers next
 * to the ideal one are tried: the smallest error wins, an equal one keeps the first found. */
static uint32_t UUART_Divider(uint32_t clockHz, uint32_t baud)
{
    static const uint32_t field[4] = {0U, 1UL << UUART_BRGEN_PDSCNT_Pos,
                                      3UL << UUART_BRGEN_PDSCNT_Pos,
                                      (3UL << UUART_BRGEN_PDSCNT_Pos) | UUART_BRGEN_PTCLKSEL_Msk};
    uint32_t best = 0U;
    uint64_t bestError = 0U;
    uint64_t bestProduced = 1U;
    uint32_t step;
    uint32_t samples;
    uint32_t side;

    if (baud == 0U)
    {
        return 0U;
    }
    for (step = 0U; step < 4U; step++)
    {
        for (samples = UUART_SAMPLES_MAX; samples >= UUART_SAMPLES_MIN; samples--)
        {
            uint64_t unit = (uint64_t)baud * ((uint64_t)samples << step);

            for (side = 0U; side < 2U; side++)
            {
                uint64_t divider = ((uint64_t)clockHz / unit) + side;
                uint64_t produced;
                uint64_t error;

                divider = (divider < 1U) ? 1U : divider;
                divider = (divider > UUART_DIVIDER_MAX) ? UUART_DIVIDER_MAX : divider;
                produced = unit * divider;
                error = (produced > clockHz) ? (produced - clockHz) : (clockHz - produced);
                /* within 1 % only: then error < 2^27 and produced < 2^33, the products fit */
                if (((error * 100U) <= produced) &&
                    ((best == 0U) || ((error * bestProduced) < (bestError * produced))))
                {
                    best = field[step] | (((uint32_t)divider - 1U) << UUART_BRGEN_CLKDIV_Pos) |
                           ((samples - 1U) << UUART_BRGEN_DSCNT_Pos);
                    bestError = error;
                    bestProduced = produced;
                }
            }
        }
    }
    return best;
}

static uint32_t UUART_IsValid(const UUART_InitTypeDef *cfg)
{
    if ((cfg->dataBits < 6U) || (cfg->dataBits > 13U) || (cfg->parity > UUART_PARITY_EVEN_BIT))
    {
        return 0U;
    }
    if ((cfg->stopBits != 1U) && (cfg->stopBits != 2U))
    {
        return 0U;
    }
    if ((cfg->flowControl & ~(UUART_FLOW_RTS | UUART_FLOW_CTS)) != 0U)
    {
        return 0U;
    }
    return ((cfg->interrupts & ~UUART_EVENTS_ALL) == 0U) ? 1U : 0U;
}

static void UUART_WriteInterrupts(UUART_T *uuart, uint32_t events)
{
    uuart->INTEN = events & UUART_TRANSFER_EVENTS;
    uuart->PROTIEN = ((events & UUART_EVENT_LINE_ERROR) != 0U) ? UUART_PROTIEN_RLSIEN_Msk : 0U;
    uuart->BUFCTL = ((events & UUART_FLAG_RX_OVERFLOW) != 0U) ? UUART_BUFCTL_RXOVIEN_Msk : 0U;
}

SPL_Status UUART_StructInit(UUART_InitTypeDef *cfg)
{
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    cfg->clockHz = 0U;
    cfg->baud = 0U;
    cfg->dataBits = 8U;
    cfg->parity = UUART_PARITY_OFF;
    cfg->stopBits = 1U;
    cfg->flowControl = UUART_FLOW_OFF;
    cfg->interrupts = 0U;
    return SPL_OK;
}

SPL_Status UUART_CalcBaud(uint32_t clockHz, uint32_t baud, uint32_t *actual)
{
    uint32_t divider;
    uint32_t ratio;

    SPL_REQUIRE(actual != NULL, SPL_ERR_PARAM);
    divider = UUART_Divider(clockHz, baud);
    if (divider == 0U)
    {
        return SPL_ERR_PARAM; /* a baud rate that cannot be met */
    }
    ratio = ((divider >> UUART_BRGEN_CLKDIV_Pos) + 1U) *
            (((divider & UUART_BRGEN_DSCNT_Msk) >> UUART_BRGEN_DSCNT_Pos) + 1U) *
            (((divider & UUART_BRGEN_PDSCNT_Msk) >> UUART_BRGEN_PDSCNT_Pos) + 1U);
    if ((divider & UUART_BRGEN_PTCLKSEL_Msk) != 0U)
    {
        ratio *= 2U;
    }
    *actual = clockHz / ratio;
    return SPL_OK;
}

SPL_Status UUART_Init(UUART_T *uuart, const UUART_InitTypeDef *cfg)
{
    uint32_t divider;
    uint32_t line;
    uint32_t control;

    M460_REQUIRE_OK(UUART_Check(uuart));
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    divider = UUART_Divider(cfg->clockHz, cfg->baud);
    if ((UUART_IsValid(cfg) == 0U) || (divider == 0U))
    {
        return SPL_ERR_PARAM; /* a field would spill over, or the baud rate cannot be met */
    }
    if (uuart->CTL != 0U)
    {
        return SPL_ERR_STATE; /* in use: the owner would lose its protocol */
    }

    line = UUART_LINECTL_LSB_Msk | (cfg->dataBits << UUART_LINECTL_DWIDTH_Pos);
    control = UUART_PROTCTL_PROTEN_Msk | cfg->flowControl;
    if (cfg->stopBits == 2U)
    {
        control |= UUART_PROTCTL_STOPB_Msk;
    }
    if (cfg->parity != UUART_PARITY_OFF)
    {
        control |= UUART_PROTCTL_PARITYEN_Msk;
    }
    if (cfg->parity == UUART_PARITY_EVEN_BIT)
    {
        control |= UUART_PROTCTL_EVENPARITY_Msk;
    }

    uuart->CTL = UUART_PROTOCOL;
    UUART_WriteInterrupts(uuart, 0U);
    uuart->PROTCTL = 0U;
    uuart->PDMACTL = 0U;
    uuart->WKCTL = 0U;
    uuart->BRGEN = divider;
    uuart->DATIN0 = (UUART_FALLING_EDGE << UUART_DATIN0_EDGEDET_Pos) | UUART_DATIN0_SYNCSEL_Msk;
    uuart->CTLIN0 = UUART_CTLIN0_SYNCSEL_Msk;
    uuart->CLKIN = 0U;
    uuart->LINECTL = line;
    uuart->BUFCTL = UUART_BUFFERS_RESET; /* trigger bits: direct write */
    uuart->PROTCTL = control;
    if ((uuart->CTL != UUART_PROTOCOL) || (uuart->BRGEN != divider) || (uuart->LINECTL != line) ||
        (uuart->PROTCTL != control))
    {
        uuart->PROTCTL = 0U;
        uuart->CTL = 0U;
        return SPL_ERR_HW;
    }
    uuart->PROTSTS = UUART_LINE_FLAGS;                            /* write-1-to-clear */
    uuart->BUFSTS = UUART_FLAG_RX_OVERFLOW >> UUART_STATUS_SHIFT; /* write-1-to-clear */
    UUART_WriteInterrupts(uuart, cfg->interrupts);
    return SPL_OK;
}

SPL_Status UUART_Disable(UUART_T *uuart)
{
    M460_REQUIRE_OK(UUART_Check(uuart));
    if ((uuart->CTL != UUART_PROTOCOL) && (uuart->CTL != 0U))
    {
        return SPL_ERR_STATE; /* another protocol owns USCI0 */
    }
    UUART_WriteInterrupts(uuart, 0U);
    uuart->PDMACTL = 0U;
    uuart->PROTCTL = 0U;
    uuart->CTL = 0U;
    (void)uuart->CTL; /* the write is out before the caller switches the clock off */
    return SPL_OK;
}

SPL_Status UUART_TryWrite(UUART_T *uuart, uint32_t data)
{
    M460_REQUIRE_OK(UUART_Check(uuart));
    if (uuart->CTL != UUART_PROTOCOL)
    {
        return SPL_ERR_STATE; /* no good UUART_Init, or another protocol */
    }
    if ((uuart->BUFSTS & UUART_BUFSTS_TXFULL_Msk) != 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    uuart->TXDAT = data & UUART_TXDAT_TXDAT_Msk;
    return SPL_OK;
}

SPL_Status UUART_TryRead(UUART_T *uuart, uint32_t *data)
{
    uint32_t word;

    M460_REQUIRE_OK(UUART_Check(uuart));
    if (uuart->CTL != UUART_PROTOCOL)
    {
        return SPL_ERR_STATE; /* the registers belong to nobody or to another protocol */
    }
    SPL_REQUIRE(data != NULL, SPL_ERR_PARAM);
    if ((uuart->BUFSTS & UUART_BUFSTS_RXEMPTY_Msk) != 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    word = uuart->RXDAT; /* takes the word */
    *data = word & ~UUART_WORD_ERRORS;
    return ((word & UUART_WORD_ERRORS) != 0U) ? SPL_ERR_HW : SPL_OK;
}

SPL_Status UUART_ReadStatus(UUART_T *uuart, uint32_t *flags)
{
    M460_REQUIRE_OK(UUART_Check(uuart));
    if (uuart->CTL != UUART_PROTOCOL)
    {
        return SPL_ERR_STATE; /* the registers belong to nobody or to another protocol */
    }
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    *flags = uuart->PROTSTS | (uuart->BUFSTS << UUART_STATUS_SHIFT);
    return SPL_OK;
}

SPL_Status UUART_ClearFlags(UUART_T *uuart, uint32_t flags)
{
    M460_REQUIRE_OK(UUART_Check(uuart));
    if (uuart->CTL != UUART_PROTOCOL)
    {
        return SPL_ERR_STATE; /* the registers belong to nobody or to another protocol */
    }
    if (flags == 0U)
    {
        return SPL_ERR_PARAM; /* nothing would happen */
    }
    if ((flags & ~UUART_FLAGS_CLEARABLE) != 0U)
    {
        return SPL_ERR_PARAM; /* a level, or a reserved bit */
    }
    uuart->PROTSTS = flags & UUART_LINE_FLAGS;   /* write-1-to-clear: direct write */
    uuart->BUFSTS = flags >> UUART_STATUS_SHIFT; /* write-1-to-clear: direct write */
    (void)uuart->BUFSTS;                         /* read-back (METHOD 1.7) */
    return SPL_OK;
}

SPL_Status UUART_SetInterrupts(UUART_T *uuart, uint32_t events)
{
    M460_REQUIRE_OK(UUART_Check(uuart));
    if (uuart->CTL != UUART_PROTOCOL)
    {
        return SPL_ERR_STATE; /* no good UUART_Init, or another protocol */
    }
    if ((events & ~UUART_EVENTS_ALL) != 0U)
    {
        return SPL_ERR_PARAM; /* a flag without an interrupt */
    }
    UUART_WriteInterrupts(uuart, events);
    return SPL_OK;
}

SPL_Status UUART_DmaConfig(UUART_T *uuart, uint32_t requests)
{
    M460_REQUIRE_OK(UUART_Check(uuart));
    if (uuart->CTL != UUART_PROTOCOL)
    {
        return SPL_ERR_STATE; /* no good UUART_Init, or another protocol */
    }
    if ((requests & ~(UUART_DMA_TX | UUART_DMA_RX)) != 0U)
    {
        return SPL_ERR_PARAM; /* another function of UUART_PDMACTL */
    }
    uuart->PDMACTL = (requests != 0U) ? (requests | UUART_PDMACTL_PDMAEN_Msk) : 0U;
    return SPL_OK;
}
