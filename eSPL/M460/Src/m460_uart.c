/* UART driver, see Inc/m460_uart.h and Docs/v0.1_UART_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_uart.h"
#include "m460_priv.h"

#define UART_INSTANCE_COUNT 10U
#define UART_INVALID_INDEX 0xFFU
#define UART_BRD_MIN 8U
#define UART_BRD_MAX 0xFFFFU
#define UART_BAUD_TOLERANCE_PER_MILLE 10U
#define UART_FUNCTION_RS485 3U
#define UART_IDLE (UART_FIFOSTS_TXEMPTYF_Msk | UART_FIFOSTS_RXIDLE_Msk)
#define UART_DMA_ALL (UART_DMA_TX | UART_DMA_RX)
#define UART_BAUD_MODE_MASK (UART_BAUD_BAUDM1_Msk | UART_BAUD_BAUDM0_Msk) /* mode 2 */

/* Instance index 0..9, UART_INVALID_INDEX for any other pointer. Pure. */
static uint32_t UART_Index(const UART_T *uart)
{
    static const uintptr_t base[UART_INSTANCE_COUNT] = {
        UART0_BASE, UART1_BASE, UART2_BASE, UART3_BASE, UART4_BASE,
        UART5_BASE, UART6_BASE, UART7_BASE, UART8_BASE, UART9_BASE};
    uint32_t index = UART_INVALID_INDEX;
    uint32_t i;

    for (i = 0U; i < UART_INSTANCE_COUNT; i++)
    {
        if ((uintptr_t)uart == base[i])
        {
            index = i;
        }
    }
    return index;
}

/* 1 when the module clock of a valid instance is on (UART0..7: CLK_APBCLK0[16..23], UART8, 9:
 * CLK_APBCLK2[16..17]). Pure. */
static uint32_t UART_ClockOn(const UART_T *uart)
{
    uint32_t index = UART_Index(uart);
    uint32_t on;

    if (index < 8U)
    {
        on = CLK->APBCLK0 & (1U << (16U + index));
    }
    else
    {
        on = CLK->APBCLK2 & (1U << (16U + (index - 8U)));
    }
    return (on != 0U) ? 1U : 0U;
}

/* Divider (BRD + 2) for the request, 0 when the request cannot be met within the tolerance. The
 * error is taken against the requested rate: |clockHz / divider - baud| / baud = |clockHz - wanted|
 * / wanted with wanted = baud * divider. The two dividers next to clockHz / baud are tried (the
 * rounded one is not always the nearer rate); an equal error keeps the smaller divider. */
static uint32_t UART_Divider(uint32_t clockHz, uint32_t baud)
{
    uint32_t best = 0U;
    uint64_t bestDiff = 0U;
    uint64_t bestWanted = 1U;
    uint64_t divider;
    uint32_t side;

    if ((clockHz == 0U) || (baud == 0U))
    {
        return 0U;
    }
    for (side = 0U; side < 2U; side++)
    {
        /* next to the ideal divider, inside the range: the end of the range may still be near */
        divider = ((uint64_t)clockHz / baud) + side;
        divider = (divider < (UART_BRD_MIN + 2U)) ? (UART_BRD_MIN + 2U) : divider;
        divider = (divider > (UART_BRD_MAX + 2U)) ? (UART_BRD_MAX + 2U) : divider;
        {
            uint64_t wanted = (uint64_t)baud * divider;
            uint64_t diff = (clockHz > wanted) ? (clockHz - wanted) : (wanted - clockHz);

            /* within the tolerance only: then diff < 2^27 and wanted < 2^33, the products fit */
            if (((diff * 1000U) <= (wanted * UART_BAUD_TOLERANCE_PER_MILLE)) &&
                ((best == 0U) || ((diff * bestWanted) < (bestDiff * wanted))))
            {
                best = (uint32_t)divider;
                bestDiff = diff;
                bestWanted = wanted;
            }
        }
    }
    return best;
}

static uint32_t UART_FrameValid(const UART_InitTypeDef *cfg)
{
    return ((cfg->dataBits >= 5U) && (cfg->dataBits <= 8U) &&
            (cfg->parity <= UART_PARITY_EVEN_BIT) && (cfg->stopBits >= 1U) && (cfg->stopBits <= 2U))
               ? 1U
               : 0U;
}

/* 1 after a good UART_Init: the mode bits are 0 after a reset, a failed UART_Init and UART_DeInit.
 */
static uint32_t UART_IsConfigured(const UART_T *uart)
{
    return ((uart->BAUD & UART_BAUD_MODE_MASK) == UART_BAUD_MODE_MASK) ? 1U : 0U;
}

/* 1: a byte in the FIFO will be sent. TX is off when UART_DirectionConfig answered BUSY: a byte
 * written then would keep TXEMPTYF at 0 and every later configuration call BUSY for ever. */
static uint32_t UART_CanSend(const UART_T *uart)
{
    return ((UART_IsConfigured(uart) != 0U) && ((uart->FUNCSEL & UART_FUNCSEL_TXRXDIS_Msk) == 0U))
               ? 1U
               : 0U;
}

SPL_Status UART_CalcBaud(uint32_t clockHz, uint32_t baud, uint32_t *actual)
{
    uint32_t divider;

    SPL_REQUIRE(actual != NULL, SPL_ERR_PARAM);
    divider = UART_Divider(clockHz, baud);
    if (divider == 0U)
    {
        return SPL_ERR_PARAM; /* a baud rate that cannot be met */
    }
    *actual = clockHz / divider;
    return SPL_OK;
}

SPL_Status UART_Init(UART_T *uart, const UART_InitTypeDef *cfg)
{
    uint32_t line;
    uint32_t baud;
    uint32_t divider;

    SPL_REQUIRE(UART_Index(uart) != UART_INVALID_INDEX, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    divider = UART_Divider(cfg->clockHz, cfg->baud);
    if ((UART_FrameValid(cfg) == 0U) || (divider == 0U))
    {
        return SPL_ERR_PARAM; /* frame field out of range, or a baud rate that cannot be met */
    }
    SPL_REQUIRE(UART_ClockOn(uart) != 0U, SPL_ERR_STATE);
    if ((uart->FIFOSTS & (UART_FIFOSTS_TXEMPTYF_Msk | UART_FIFOSTS_RXIDLE_Msk)) !=
        (UART_FIFOSTS_TXEMPTYF_Msk | UART_FIFOSTS_RXIDLE_Msk))
    {
        return SPL_BUSY; /* a frame is in flight: the FIFO reset would cut it */
    }

    line = (uint32_t)cfg->dataBits - 5U; /* WLS */
    if (cfg->stopBits == 2U)
    {
        line |= UART_LINE_NSB_Msk;
    }
    if (cfg->parity != UART_PARITY_OFF)
    {
        line |= UART_LINE_PBE_Msk;
    }
    if (cfg->parity == UART_PARITY_EVEN_BIT)
    {
        line |= UART_LINE_EPE_Msk;
    }
    baud = UART_BAUD_MODE_MASK | (divider - 2U);

    uart->INTEN = 0U;
    /* TX / RX off while the frame registers change (the instance is idle, checked above). */
    uart->FUNCSEL = UART_FUNCSEL_TXRXDIS_Msk;
    uart->LINE = line;
    uart->BAUD = baud;
    /* BRD is not compared: it reads the old value for a moment after the write (HW-019). The mode
       bits prove that the register took the write. */
    if ((uart->LINE != line) || (UART_IsConfigured(uart) == 0U))
    {
        uart->BAUD = 0U;   /* UART_IsConfigured: 0 */
        return SPL_ERR_HW; /* TX / RX stay disabled */
    }
    uart->FUNCSEL = 0U; /* UART function, TX and RX enabled */
    /* FIFO reset after TX / RX are on: the TRM does not define RXRST / TXRST for a disabled UART.
       Trigger bits (cleared by hardware): direct write, RX trigger level 1 byte. A frame that
       started since the idle check would be cut by RXRST (TRM UART_FIFO note 2): BUSY. */
    if ((uart->FIFOSTS & UART_FIFOSTS_RXIDLE_Msk) == 0U)
    {
        return SPL_BUSY;
    }
    uart->FIFO = UART_FIFO_RXRST_Msk | UART_FIFO_TXRST_Msk;
    uart->FIFOSTS = UART_CLEARABLE_FLAGS; /* write-1-to-clear: direct write */
    return SPL_OK;
}

SPL_Status UART_DeInit(UART_T *uart)
{
    SPL_REQUIRE(UART_Index(uart) != UART_INVALID_INDEX, SPL_ERR_PARAM);
    SPL_REQUIRE(UART_ClockOn(uart) != 0U, SPL_ERR_STATE);
    if ((uart->FIFOSTS & UART_FIFOSTS_TXEMPTYF_Msk) == 0U)
    {
        return SPL_BUSY; /* last frame not sent yet */
    }
    uart->INTEN = 0U;
    if ((uart->FIFOSTS & UART_FIFOSTS_TXEMPTYF_Msk) == 0U)
    {
        return SPL_BUSY; /* a byte came before the enables fell: it needs the transmitter */
    }
    /* No FIFO reset here: RX is still on and a reset would race a frame in flight (TRM: wait for
       RXIDLE first). TXRXDIS lets the frame finish; the next UART_Init resets both FIFOs. */
    uart->FUNCSEL = UART_FUNCSEL_TXRXDIS_Msk;
    if ((uart->FIFOSTS & UART_FIFOSTS_RXIDLE_Msk) == 0U)
    {
        return SPL_BUSY; /* that frame still needs the baud rate (HW-083) */
    }
    uart->BAUD = 0U; /* UART_IsConfigured: 0 */
    return SPL_OK;
}

SPL_Status UART_TryWrite(UART_T *uart, uint8_t data)
{
    SPL_REQUIRE(UART_Index(uart) != UART_INVALID_INDEX, SPL_ERR_PARAM);
    SPL_REQUIRE(UART_ClockOn(uart) != 0U, SPL_ERR_STATE);
    if (UART_CanSend(uart) == 0U)
    {
        return SPL_ERR_STATE; /* no good UART_Init, or TX is off */
    }
    if ((uart->FIFOSTS & UART_FIFOSTS_TXFULL_Msk) != 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    uart->DAT = data;
    return SPL_OK;
}

SPL_Status UART_TryRead(UART_T *uart, uint8_t *data)
{
    uint32_t status;

    SPL_REQUIRE(UART_Index(uart) != UART_INVALID_INDEX, SPL_ERR_PARAM);
    SPL_REQUIRE(data != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(UART_ClockOn(uart) != 0U, SPL_ERR_STATE);
    status = uart->FIFOSTS;
    if ((status & UART_LINE_ERROR_FLAGS) != 0U)
    {
        return SPL_ERR_HW; /* line error pending: reported, not consumed */
    }
    if ((status & UART_FIFOSTS_RXEMPTY_Msk) != 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    *data = (uint8_t)uart->DAT; /* pops one FIFO entry */
    return SPL_OK;
}

SPL_Status UART_IsTxComplete(UART_T *uart, uint8_t *complete)
{
    SPL_REQUIRE(UART_Index(uart) != UART_INVALID_INDEX, SPL_ERR_PARAM);
    SPL_REQUIRE(complete != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(UART_ClockOn(uart) != 0U, SPL_ERR_STATE);
    *complete = ((uart->FIFOSTS & UART_FIFOSTS_TXEMPTYF_Msk) != 0U) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status UART_GetStatusFlags(UART_T *uart, uint32_t *flags)
{
    SPL_REQUIRE(UART_Index(uart) != UART_INVALID_INDEX, SPL_ERR_PARAM);
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(UART_ClockOn(uart) != 0U, SPL_ERR_STATE);
    *flags = uart->FIFOSTS;
    return SPL_OK;
}

SPL_Status UART_ClearStatusFlags(UART_T *uart, uint32_t flags)
{
    SPL_REQUIRE(UART_Index(uart) != UART_INVALID_INDEX, SPL_ERR_PARAM);
    if (flags == 0U)
    {
        return SPL_ERR_PARAM; /* nothing would happen */
    }
    if ((flags & ~UART_CLEARABLE_FLAGS) != 0U)
    {
        return SPL_ERR_PARAM; /* reserved or read-only bit: never written */
    }
    SPL_REQUIRE(UART_ClockOn(uart) != 0U, SPL_ERR_STATE);
    uart->FIFOSTS = flags; /* write-1-to-clear: direct write of the mask */
    (void)uart->FIFOSTS;   /* read-back (METHOD 1.7) */
    return SPL_OK;
}

SPL_Status UART_EnableInterrupts(UART_T *uart, uint32_t interrupts)
{
    SPL_REQUIRE(UART_Index(uart) != UART_INVALID_INDEX, SPL_ERR_PARAM);
    if (interrupts == 0U)
    {
        return SPL_ERR_PARAM; /* nothing would happen */
    }
    if ((interrupts & ~UART_INTERRUPTS_OFFERED) != 0U)
    {
        return SPL_ERR_PARAM; /* another function of UART_INTEN */
    }
    SPL_REQUIRE(UART_ClockOn(uart) != 0U, SPL_ERR_STATE);
    if (UART_IsConfigured(uart) == 0U)
    {
        return SPL_ERR_STATE; /* no good UART_Init */
    }
    uart->INTEN |= interrupts;
    return SPL_OK;
}

SPL_Status UART_DisableInterrupts(UART_T *uart, uint32_t interrupts)
{
    SPL_REQUIRE(UART_Index(uart) != UART_INVALID_INDEX, SPL_ERR_PARAM);
    if (interrupts == 0U)
    {
        return SPL_ERR_PARAM; /* nothing would happen */
    }
    if ((interrupts & ~UART_INTERRUPTS_OFFERED) != 0U)
    {
        return SPL_ERR_PARAM; /* another function of UART_INTEN */
    }
    SPL_REQUIRE(UART_ClockOn(uart) != 0U, SPL_ERR_STATE);
    uart->INTEN &= ~interrupts;
    return SPL_OK;
}

SPL_Status UART_DirectionConfig(UART_T *uart, uint32_t direction, uint32_t holdClocks)
{
    SPL_REQUIRE(UART_Index(uart) != UART_INVALID_INDEX, SPL_ERR_PARAM);
    if ((direction > UART_DIRECTION_LOW) || (holdClocks > UART_DIRECTION_HOLD_MAX))
    {
        return SPL_ERR_PARAM; /* the driver enable would have the wrong level or length */
    }
    SPL_REQUIRE(UART_ClockOn(uart) != 0U, SPL_ERR_STATE);
    if (UART_IsConfigured(uart) == 0U)
    {
        return SPL_ERR_STATE; /* no good UART_Init */
    }
    if ((uart->INTEN & UART_INTEN_TXPDMAEN_Msk) != 0U)
    {
        return SPL_ERR_STATE; /* the PDMA would fill the FIFO of a stopped transmitter */
    }
    if ((uart->FIFOSTS & UART_IDLE) != UART_IDLE)
    {
        return SPL_BUSY; /* a frame is in flight */
    }
    uart->FUNCSEL |= UART_FUNCSEL_TXRXDIS_Msk;
    if ((uart->FIFOSTS & UART_FIFOSTS_TXRXACT_Msk) != 0U)
    {
        return SPL_BUSY; /* TX / RX still active: MODEM must not change (TRM RTSACTLV) */
    }
    if (direction == UART_DIRECTION_OFF)
    {
        uart->ALTCTL &= ~UART_ALTCTL_RS485AUD_Msk;
        uart->FUNCSEL = 0U;
    }
    else
    {
        /* RTS = 1 (inactive): the level of the pin whenever the hardware does not control it */
        uart->MODEM =
            UART_MODEM_RTS_Msk | ((direction == UART_DIRECTION_LOW) ? UART_MODEM_RTSACTLV_Msk : 0U);
        uart->RS485DD = holdClocks;
        uart->ALTCTL |= UART_ALTCTL_RS485AUD_Msk;
        uart->FUNCSEL = UART_FUNCTION_RS485;
    }
    return SPL_OK;
}

SPL_Status UART_RxTimeoutConfig(UART_T *uart, uint32_t bitTimes)
{
    SPL_REQUIRE(UART_Index(uart) != UART_INVALID_INDEX, SPL_ERR_PARAM);
    if ((bitTimes > UART_RX_TIMEOUT_MAX) || ((bitTimes != 0U) && (bitTimes < UART_RX_TIMEOUT_MIN)))
    {
        return SPL_ERR_PARAM; /* other field of UART_TOUT, or a time-out inside a frame */
    }
    SPL_REQUIRE(UART_ClockOn(uart) != 0U, SPL_ERR_STATE);
    if ((bitTimes != 0U) && (UART_IsConfigured(uart) == 0U))
    {
        return SPL_ERR_STATE; /* no good UART_Init */
    }
    if (bitTimes == 0U)
    {
        uart->INTEN &= ~UART_INTEN_TOCNTEN_Msk;
    }
    else
    {
        uart->TOUT = bitTimes; /* DLY (gap between sent characters) = 0 */
        uart->INTEN |= UART_INTEN_TOCNTEN_Msk;
    }
    return SPL_OK;
}

SPL_Status UART_IsRxTimeout(UART_T *uart, uint8_t *expired)
{
    SPL_REQUIRE(UART_Index(uart) != UART_INVALID_INDEX, SPL_ERR_PARAM);
    SPL_REQUIRE(expired != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(UART_ClockOn(uart) != 0U, SPL_ERR_STATE);
    if ((uart->INTEN & (UART_DMA_TX | UART_DMA_RX)) != 0U)
    {
        return SPL_ERR_STATE; /* RXTOIF is valid only with both PDMA requests off (TRM INTSTS) */
    }
    *expired = ((uart->INTSTS & UART_INTSTS_RXTOIF_Msk) != 0U) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status UART_DmaConfig(UART_T *uart, uint32_t requests)
{
    SPL_REQUIRE(UART_Index(uart) != UART_INVALID_INDEX, SPL_ERR_PARAM);
    if ((requests & ~UART_DMA_ALL) != 0U)
    {
        return SPL_ERR_PARAM; /* another function of UART_INTEN */
    }
    SPL_REQUIRE(UART_ClockOn(uart) != 0U, SPL_ERR_STATE);
    if ((requests != 0U) && (UART_CanSend(uart) == 0U))
    {
        return SPL_ERR_STATE; /* no good UART_Init, or TX and RX are off */
    }
    uart->INTEN = (uart->INTEN & ~UART_DMA_ALL) | requests;
    return SPL_OK;
}
