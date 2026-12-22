/* USART / UART / LPUART driver (Docs/v0.3_USART_CONTRACT.md). No static state, no waits.
 *
 * Port source (METHOD section 8): STM32G4_SPL/Src/stm32g4_usart.c, Mcu-Spl commit 8a86666
 * (USART_InitEx BRR computation, x8 rounding of v0.11.1 USART-L1, LPUART low-BRR rule, Disable BUSY
 * of v0.13.4 issue #9, 9-bit guard of v0.13.3 issue #3). Every `#if defined(...)` instance guard of
 * the G4 file was dropped: H743 CMSIS defines all nine instances and the list is checked with
 * IS_UART_INSTANCE / IS_LPUART_INSTANCE (contract "Port koruma listesi"). */
/* Library unit: spl_check.h link guard reference is produced here too (CHECK_LEVEL.md 3.2). */
#define SPL_LIBRARY_BUILD 1
#include "stm32h7_usart.h"

#define USART_KERNEL_MAX_HZ 125000000U /* RM0433 Table 60, VOS0 column */
#define USART_BRR_MIN 0x10U            /* USARTDIV >= 16 (RM0433 48.5.7) */
#define LPUART_BRR_MIN 0x300U          /* RM0433 49.7.5 "forbidden ... lower than 0x300" */
#define LPUART_BRR_MAX 0xFFFFFU        /* BRR[19:0] */
#define LPUART_BRR_ERRATA_TOP 0x400U   /* ES0392 2.21.2: ratio BRR / 256 below 4 */
#define USART_ERR_FLAGS (USART_ISR_PE | USART_ISR_FE | USART_ISR_NE | USART_ISR_ORE)
#define USART_CR1_FIFO_IE (USART_CR1_RXFFIE | USART_CR1_TXFEIE)
#define USART_CR3_FIFO_IE (USART_CR3_RXFTIE | USART_CR3_TXFTIE)
#define USART_FIFO_STATUS_ALL                                                                      \
    (USART_ISR_TXFT | USART_ISR_RXFT | USART_ISR_RXFF | USART_ISR_TXFE | USART_ISR_TXE_TXFNF |     \
     USART_ISR_RXNE_RXFNE)

/* ICR clear bits share the ISR positions for PE..ORE (RM0433 48.8.9 / 48.8.11). */
typedef char
    usart_icr_matches_isr[((USART_ICR_PECF == USART_ISR_PE) && (USART_ICR_FECF == USART_ISR_FE) &&
                           (USART_ICR_NECF == USART_ISR_NE) && (USART_ICR_ORECF == USART_ISR_ORE) &&
                           (USART_ERRORS_ALL == USART_ERR_FLAGS))
                              ? 1
                              : -1];

static uint32_t Usart_Valid(const USART_TypeDef *u)
{
    return ((u != (const USART_TypeDef *)0) && (IS_UART_INSTANCE(u) || IS_LPUART_INSTANCE(u))) ? 1U
                                                                                               : 0U;
}

static uint32_t Usart_IsLp(const USART_TypeDef *u)
{
    return (u == LPUART1) ? 1U : 0U;
}

/* 1 when the data field is 9 bits (M1 = 0, M0 = 1, PCE = 0, RM0433 48.8.1). */
static uint32_t Usart_NineBits(uint32_t cr1)
{
    return ((cr1 & (USART_CR1_M0 | USART_CR1_M1 | USART_CR1_PCE)) == USART_CR1_M0) ? 1U : 0U;
}

/* Divider d whose rate num / d is nearest to den (M460-002 propagation, M460 WORK_QUEUE Q-008): of
 * the two dividers next to num / den the one with the smaller |num / d - den|, compared without
 * division as |num - den * d| / d; an equal error keeps the smaller divider. Rounding num / den is
 * not always the nearer rate (16.49 -> 16 gives 3.06 %, 17 gives 3.00 %). The result may be outside
 * the divider range: the caller rejects it, it is not clamped (no baud tolerance here, a clamp would
 * hide any error). den != 0; num, den < 2^41, so the products fit in 64 bits. */
static uint64_t Usart_NearestDiv(uint64_t num, uint64_t den)
{
    const uint64_t lo_div = num / den;
    const uint64_t hi_div = lo_div + 1U;
    const uint64_t lo_err = num - (den * lo_div); /* rate of lo_div: den + lo_err / lo_div */
    const uint64_t hi_err = (den * hi_div) - num; /* rate of hi_div: den - hi_err / hi_div */
    uint64_t div = hi_div;

    if ((lo_div != 0U) && ((lo_err * hi_div) <= (hi_err * lo_div)))
    {
        div = lo_div;
    }
    return div;
}

/* BRR for cfg (already range-checked); 0 when the baud rate is not reachable. */
static uint32_t Usart_ComputeBrr(uint32_t lp, const USART_InitExTypeDef *cfg)
{
    static const uint16_t presc_div[12] = {1U, 2U, 4U, 6U, 8U, 10U, 12U, 16U, 32U, 64U, 128U, 256U};
    const uint64_t den = (uint64_t)cfg->baudrate * presc_div[cfg->prescaler];
    const uint64_t f = (uint64_t)cfg->kernel_hz;
    uint64_t div;

    if (lp != 0U)
    {
        /* RM0433 49.4.7 / 49.7.5: baud = 256 f / BRR; f in [3 baud, 4096 baud]. */
        if ((f < (3U * den)) || (f > (4096U * den)))
        {
            return 0U;
        }
        div = Usart_NearestDiv(f * 256U, den);
        if ((div < LPUART_BRR_MIN) || (div > LPUART_BRR_MAX))
        {
            return 0U;
        }
        /* ERRATA ES0392 2.21.2: TX jitter when BRR / 256 is non-integer in 3..4. */
        if ((div > LPUART_BRR_MIN) && (div < LPUART_BRR_ERRATA_TOP))
        {
            return 0U;
        }
        return (uint32_t)div;
    }
    if (cfg->oversampling == USART_OVERSAMPLING_8)
    {
        /* RM0433 48.5.7: BRR[15:4] = USARTDIV[15:4], BRR[3] = 0, BRR[2:0] = USARTDIV[3:0] >> 1U;
         * USARTDIV[0] is lost: USARTDIV = 2 k, k the nearest-rate divider of f / baud. */
        div = 2U * Usart_NearestDiv(f, den);
        if ((div < USART_BRR_MIN) || (div > 0xFFFFU))
        {
            return 0U;
        }
        return (uint32_t)((div & 0xFFF0U) | ((div & 0x000FU) >> 1U));
    }
    div = Usart_NearestDiv(f, den);
    if ((div < USART_BRR_MIN) || (div > 0xFFFFU))
    {
        return 0U;
    }
    return (uint32_t)div;
}

SPL_Status USART_InitEx(USART_TypeDef *instance, const USART_InitExTypeDef *cfg)
{
    uint32_t lp;
    uint32_t brr;
    uint32_t cr1 = 0U;
    uint32_t cr2;
    uint32_t cr3 = 0U;

    SPL_REQUIRE(Usart_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != (const USART_InitExTypeDef *)0, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->kernel_hz != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->kernel_hz <= USART_KERNEL_MAX_HZ, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->baudrate != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->word_length >= USART_WORDLENGTH_7B, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->word_length <= USART_WORDLENGTH_9B, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->parity <= USART_PARITY_ODD, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->stop_bits <= USART_STOPBITS_1_5, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->oversampling <= USART_OVERSAMPLING_8, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->prescaler <= USART_PRESC_DIV256, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->direction != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->direction & ~(USART_DIR_TX | USART_DIR_RX)) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->flow_control <= USART_FLOW_RTS_CTS, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->options & ~(USART_OPT_MSBFIRST | USART_OPT_SWAP | USART_OPT_TXINV |
                                  USART_OPT_RXINV | USART_OPT_DATAINV | USART_OPT_HALF_DUPLEX)) ==
                    0U,
                SPL_ERR_PARAM);
    lp = Usart_IsLp(instance);
    /* 0.5 / 1.5 stop bits: smartcard only (RM0433 48.5.6), smartcard is out of scope (K-3). */
    SPL_REQUIRE(cfg->stop_bits != USART_STOPBITS_0_5, SPL_ERR_UNSUPPORTED);
    SPL_REQUIRE(cfg->stop_bits != USART_STOPBITS_1_5, SPL_ERR_UNSUPPORTED);
    SPL_REQUIRE(!((lp != 0U) && (cfg->oversampling == USART_OVERSAMPLING_8)),
                SPL_ERR_UNSUPPORTED); /* LPUART_CR1 bit 15 reserved (RM0433 49.7.1) */
    brr = Usart_ComputeBrr(lp, cfg);
    SPL_REQUIRE(brr != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((instance->CR1 & USART_CR1_UE) == 0U, SPL_ERR_STATE);
    if (cfg->word_length == USART_WORDLENGTH_7B)
    {
        cr1 |= USART_CR1_M1;
    }
    else if (cfg->word_length == USART_WORDLENGTH_9B)
    {
        cr1 |= USART_CR1_M0;
    }
    else
    {
        /* 8 bits: M = 00 */
    }
    if (cfg->parity != USART_PARITY_NONE)
    {
        cr1 |= USART_CR1_PCE;
        if (cfg->parity == USART_PARITY_ODD)
        {
            cr1 |= USART_CR1_PS;
        }
    }
    if (cfg->oversampling == USART_OVERSAMPLING_8)
    {
        cr1 |= USART_CR1_OVER8;
    }
    if ((cfg->direction & USART_DIR_TX) != 0U)
    {
        cr1 |= USART_CR1_TE;
    }
    if ((cfg->direction & USART_DIR_RX) != 0U)
    {
        cr1 |= USART_CR1_RE;
    }
    cr2 = ((uint32_t)cfg->stop_bits << USART_CR2_STOP_Pos) & USART_CR2_STOP;
    if ((cfg->options & USART_OPT_MSBFIRST) != 0U)
    {
        cr2 |= USART_CR2_MSBFIRST;
    }
    if ((cfg->options & USART_OPT_SWAP) != 0U)
    {
        cr2 |= USART_CR2_SWAP;
    }
    if ((cfg->options & USART_OPT_TXINV) != 0U)
    {
        cr2 |= USART_CR2_TXINV;
    }
    if ((cfg->options & USART_OPT_RXINV) != 0U)
    {
        cr2 |= USART_CR2_RXINV;
    }
    if ((cfg->options & USART_OPT_DATAINV) != 0U)
    {
        cr2 |= USART_CR2_DATAINV;
    }
    if ((cfg->flow_control & USART_FLOW_RTS) != 0U)
    {
        cr3 |= USART_CR3_RTSE;
    }
    if ((cfg->flow_control & USART_FLOW_CTS) != 0U)
    {
        cr3 |= USART_CR3_CTSE;
    }
    if ((cfg->options & USART_OPT_HALF_DUPLEX) != 0U)
    {
        cr3 |= USART_CR3_HDSEL; /* LINEN/CLKEN/SCEN/IREN = 0 by the full writes (48.5.15) */
    }
    /* Order PRESC -> BRR -> CR2 -> CR3 -> CR1 (UE = 0: free in RM). ONEBIT, OVRDIS, ABREN = 0. */
    instance->PRESC = (uint32_t)cfg->prescaler;
    instance->BRR = brr;
    instance->CR2 = cr2;
    instance->CR3 = cr3;
    instance->CR1 = cr1;
    return SPL_OK;
}

SPL_Status USART_Enable(USART_TypeDef *instance)
{
    uint32_t min;

    SPL_REQUIRE(Usart_Valid(instance) != 0U, SPL_ERR_PARAM);
    if ((instance->CR1 & USART_CR1_UE) != 0U)
    {
        return SPL_OK;
    }
    min = (Usart_IsLp(instance) != 0U) ? LPUART_BRR_MIN : USART_BRR_MIN;
    SPL_REQUIRE(instance->BRR >= min, SPL_ERR_STATE); /* reset BRR = 0: USART_InitEx first */
    instance->CR1 = instance->CR1 | USART_CR1_UE;
    return SPL_OK;
}

SPL_Status USART_Disable(USART_TypeDef *instance)
{
    uint32_t isr;

    SPL_REQUIRE(Usart_Valid(instance) != 0U, SPL_ERR_PARAM);
    if ((instance->CR1 & USART_CR1_UE) == 0U)
    {
        return SPL_OK;
    }
    SPL_REQUIRE((instance->CR3 & (USART_CR3_DMAT | USART_CR3_DMAR)) == 0U,
                SPL_ERR_STATE); /* DMA requests on: disable the stream and the request bits first */
    isr = instance->ISR;
    if ((isr & USART_ISR_TC) == 0U)
    {
        return SPL_BUSY; /* last frame still on the line (RM0433 48.8.1 UE note); TE not checked */
    }
    if ((isr & USART_ERR_FLAGS) != 0U)
    {
        return SPL_ERR_HW; /* UE = 0 would reset the error flags: capture and clear them first */
    }
    instance->CR1 = instance->CR1 & ~USART_CR1_UE;
    return SPL_OK;
}

SPL_Status USART_Abort(USART_TypeDef *instance)
{
    SPL_REQUIRE(Usart_Valid(instance) != 0U, SPL_ERR_PARAM);
    instance->CR1 = instance->CR1 & ~USART_CR1_UE; /* deliberate: flags reset by hardware */
    return SPL_OK;
}

SPL_Status USART_FifoConfig(USART_TypeDef *instance, uint8_t enable, uint8_t tx_threshold,
                            uint8_t rx_threshold)
{
    SPL_REQUIRE(Usart_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(enable <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(tx_threshold <= USART_FIFO_THRESHOLD_EMPTY_FULL, SPL_ERR_PARAM);
    SPL_REQUIRE(rx_threshold <= USART_FIFO_THRESHOLD_EMPTY_FULL, SPL_ERR_PARAM);
    SPL_REQUIRE(!((Usart_IsLp(instance) != 0U) && ((tx_threshold == USART_FIFO_THRESHOLD_1_2) ||
                                                   (rx_threshold == USART_FIFO_THRESHOLD_1_2))),
                SPL_ERR_UNSUPPORTED); /* RM0433 49.7.4 lists "110" for 1/2 (USART-A4) */
    SPL_REQUIRE((instance->CR1 & USART_CR1_UE) == 0U, SPL_ERR_STATE);
    SPL_REQUIRE(!((enable == 0U) && (((instance->CR1 & USART_CR1_FIFO_IE) != 0U) ||
                                     ((instance->CR3 & USART_CR3_FIFO_IE) != 0U))),
                SPL_ERR_STATE); /* FIFO interrupts on: CR1 31:30 reserved without FIFO (48.8.2) */
    instance->CR1 =
        (instance->CR1 & ~USART_CR1_FIFOEN) | ((uint32_t)enable << USART_CR1_FIFOEN_Pos);
    instance->CR3 = (instance->CR3 & ~(USART_CR3_TXFTCFG | USART_CR3_RXFTCFG)) |
                    ((uint32_t)tx_threshold << USART_CR3_TXFTCFG_Pos) |
                    ((uint32_t)rx_threshold << USART_CR3_RXFTCFG_Pos);
    return SPL_OK;
}

SPL_Status USART_RtoConfig(USART_TypeDef *instance, uint8_t enable, uint32_t timeout_bits)
{
    SPL_REQUIRE(Usart_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(enable <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(timeout_bits <= (USART_RTOR_RTO_Msk >> USART_RTOR_RTO_Pos), SPL_ERR_PARAM);
    SPL_REQUIRE(Usart_IsLp(instance) == 0U,
                SPL_ERR_UNSUPPORTED); /* no receiver timeout on LPUART1 (RM0433 Table 402) */
    instance->RTOR = timeout_bits << USART_RTOR_RTO_Pos; /* BLEN = 0 */
    instance->CR2 = (instance->CR2 & ~USART_CR2_RTOEN) | ((uint32_t)enable << USART_CR2_RTOEN_Pos);
    return SPL_OK;
}

/* Common TX check: UE and TE set. */
static SPL_Status Usart_TxCheck(uint32_t cr1)
{
    SPL_REQUIRE((cr1 & USART_CR1_UE) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE((cr1 & USART_CR1_TE) != 0U, SPL_ERR_STATE);
    return SPL_OK;
}

SPL_Status USART_TryWrite(USART_TypeDef *instance, uint8_t data)
{
    uint32_t cr1;
    uint32_t bits;
    SPL_Status st;

    SPL_REQUIRE(Usart_Valid(instance) != 0U, SPL_ERR_PARAM);
    cr1 = instance->CR1;
    st = Usart_TxCheck(cr1);
    if (st != SPL_OK)
    {
        return st;
    }
    SPL_REQUIRE(Usart_NineBits(cr1) == 0U,
                SPL_ERR_STATE); /* 9-bit data field: use USART_TryWrite9 */
    /* CCL-2: 7-bit field (or 8 bits with parity): TDR carries 7 (6) data bits, a byte that does not
     * fit would be cut silently. */
    bits = ((cr1 & USART_CR1_M1) != 0U) ? 7U : 8U;
    if ((cr1 & USART_CR1_PCE) != 0U)
    {
        bits--;
    }
    SPL_REQUIRE((uint32_t)data < ((uint32_t)1U << bits), SPL_ERR_PARAM);
    if ((instance->ISR & USART_ISR_TXE_TXFNF) == 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    instance->TDR = (uint32_t)data;
    return SPL_OK;
}

SPL_Status USART_TryWrite9(USART_TypeDef *instance, uint16_t data)
{
    uint32_t cr1;
    uint32_t bits;
    SPL_Status st;

    SPL_REQUIRE(Usart_Valid(instance) != 0U, SPL_ERR_PARAM);
    cr1 = instance->CR1;
    st = Usart_TxCheck(cr1);
    if (st != SPL_OK)
    {
        return st;
    }
    bits = 8U; /* MISRA 10.6: no composite 8-bit-constant expression assigned to uint32_t */
    if ((cr1 & USART_CR1_M0) != 0U)
    {
        bits = 9U;
    }
    else if ((cr1 & USART_CR1_M1) != 0U)
    {
        bits = 7U;
    }
    else
    {
        /* 8 data bits */
    }
    if ((cr1 & USART_CR1_PCE) != 0U)
    {
        bits--;
    }
    SPL_REQUIRE((uint32_t)data < ((uint32_t)1U << bits), SPL_ERR_PARAM);
    if ((instance->ISR & USART_ISR_TXE_TXFNF) == 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    instance->TDR = (uint32_t)data;
    return SPL_OK;
}

/* Common RX checks: UE and RE set; errors -> ERR_HW (RDR not read); WOULD_BLOCK on empty. */
static SPL_Status Usart_RxCheck(const USART_TypeDef *u, uint32_t cr1, uint32_t eight)
{
    uint32_t isr;

    SPL_REQUIRE((cr1 & USART_CR1_UE) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE((cr1 & USART_CR1_RE) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(!((eight != 0U) && (Usart_NineBits(cr1) != 0U)),
                SPL_ERR_STATE); /* 9-bit data field: use USART_TryRead9 */
    isr = u->ISR;
    if ((isr & USART_ERR_FLAGS) != 0U)
    {
        return SPL_ERR_HW;
    }
    if ((isr & USART_ISR_RXNE_RXFNE) == 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    return SPL_OK;
}

SPL_Status USART_TryRead(USART_TypeDef *instance, uint8_t *data)
{
    SPL_Status st;

    SPL_REQUIRE(Usart_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(data != (uint8_t *)0, SPL_ERR_PARAM);
    st = Usart_RxCheck(instance, instance->CR1, 1U);
    if (st != SPL_OK)
    {
        return st;
    }
    *data = (uint8_t)(instance->RDR & 0xFFU); /* pops one RX entry */
    return SPL_OK;
}

SPL_Status USART_TryRead9(USART_TypeDef *instance, uint16_t *data)
{
    SPL_Status st;

    SPL_REQUIRE(Usart_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(data != (uint16_t *)0, SPL_ERR_PARAM);
    st = Usart_RxCheck(instance, instance->CR1, 0U);
    if (st != SPL_OK)
    {
        return st;
    }
    *data = (uint16_t)(instance->RDR & USART_RDR_RDR);
    return SPL_OK;
}

SPL_Status USART_Ready(const USART_TypeDef *instance, uint8_t *tx_ready, uint8_t *rx_ready)
{
    uint32_t cr1;
    uint32_t isr;

    SPL_REQUIRE(Usart_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(tx_ready != (uint8_t *)0, SPL_ERR_PARAM);
    SPL_REQUIRE(rx_ready != (uint8_t *)0, SPL_ERR_PARAM);
    cr1 = instance->CR1;
    SPL_REQUIRE((cr1 & USART_CR1_UE) != 0U, SPL_ERR_STATE);
    isr = instance->ISR;
    *tx_ready = (((cr1 & USART_CR1_TE) != 0U) && ((isr & USART_ISR_TEACK) != 0U)) ? 1U : 0U;
    *rx_ready = (((cr1 & USART_CR1_RE) != 0U) && ((isr & USART_ISR_REACK) != 0U)) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status USART_GetFifoStatus(const USART_TypeDef *instance, uint32_t *status)
{
    SPL_REQUIRE(Usart_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(status != (uint32_t *)0, SPL_ERR_PARAM);
    SPL_REQUIRE((instance->CR1 & USART_CR1_FIFOEN) != 0U, SPL_ERR_STATE);
    *status = instance->ISR & USART_FIFO_STATUS_ALL;
    return SPL_OK;
}

SPL_Status USART_ErrorFlags(const USART_TypeDef *instance, uint32_t *errors)
{
    SPL_REQUIRE(Usart_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(errors != (uint32_t *)0, SPL_ERR_PARAM);
    *errors = instance->ISR & USART_ERR_FLAGS;
    return SPL_OK;
}

/* Write-1-to-clear port: only the requested bits, never read-modify-write; ISR read back. */
static void Usart_Clear(USART_TypeDef *u, uint32_t bits)
{
    u->ICR = bits;
    (void)u->ISR;
}

SPL_Status USART_ClearErrorFlags(USART_TypeDef *instance, uint32_t errors)
{
    SPL_REQUIRE(Usart_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(errors != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((errors & ~USART_ERRORS_ALL) == 0U, SPL_ERR_PARAM);
    Usart_Clear(instance, errors);
    return SPL_OK;
}

SPL_Status USART_DiscardRx(USART_TypeDef *instance)
{
    SPL_REQUIRE(Usart_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((instance->CR1 & USART_CR1_UE) != 0U, SPL_ERR_STATE);
    instance->RQR = USART_RQR_RXFRQ;
    return SPL_OK;
}

SPL_Status USART_FlushTx(USART_TypeDef *instance)
{
    uint32_t cr1;

    SPL_REQUIRE(Usart_Valid(instance) != 0U, SPL_ERR_PARAM);
    cr1 = instance->CR1;
    SPL_REQUIRE((cr1 & USART_CR1_UE) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE((cr1 & USART_CR1_FIFOEN) != 0U,
                SPL_ERR_STATE); /* TXFRQ without FIFO is smartcard only (RM0433 48.8.8) */
    instance->RQR = USART_RQR_TXFRQ;
    return SPL_OK;
}

static SPL_Status Usart_Flag(const USART_TypeDef *u, uint8_t *out, uint32_t flag)
{
    SPL_REQUIRE(Usart_Valid(u) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(out != (uint8_t *)0, SPL_ERR_PARAM);
    *out = ((u->ISR & flag) != 0U) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status USART_TxComplete(const USART_TypeDef *instance, uint8_t *complete)
{
    return Usart_Flag(instance, complete, USART_ISR_TC);
}

SPL_Status USART_ClearTxComplete(USART_TypeDef *instance)
{
    SPL_REQUIRE(Usart_Valid(instance) != 0U, SPL_ERR_PARAM);
    Usart_Clear(instance, USART_ICR_TCCF);
    return SPL_OK;
}

SPL_Status USART_IdleDetected(const USART_TypeDef *instance, uint8_t *idle)
{
    return Usart_Flag(instance, idle, USART_ISR_IDLE);
}

SPL_Status USART_ClearIdle(USART_TypeDef *instance)
{
    SPL_REQUIRE(Usart_Valid(instance) != 0U, SPL_ERR_PARAM);
    Usart_Clear(instance, USART_ICR_IDLECF);
    return SPL_OK;
}

SPL_Status USART_RtoDetected(const USART_TypeDef *instance, uint8_t *rto)
{
    SPL_REQUIRE(Usart_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(rto != (uint8_t *)0, SPL_ERR_PARAM);
    SPL_REQUIRE(Usart_IsLp(instance) == 0U, SPL_ERR_UNSUPPORTED);
    *rto = ((instance->ISR & USART_ISR_RTOF) != 0U) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status USART_ClearRto(USART_TypeDef *instance)
{
    SPL_REQUIRE(Usart_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Usart_IsLp(instance) == 0U, SPL_ERR_UNSUPPORTED);
    Usart_Clear(instance, USART_ICR_RTOCF);
    return SPL_OK;
}

SPL_Status USART_ITConfig(USART_TypeDef *instance, uint32_t it_mask, uint8_t enable)
{
    uint32_t m1 = 0U;
    uint32_t m3 = 0U;

    SPL_REQUIRE(Usart_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(it_mask != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((it_mask & ~USART_IT_ALL) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(enable <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(!((Usart_IsLp(instance) != 0U) && ((it_mask & USART_IT_RTO) != 0U)),
                SPL_ERR_UNSUPPORTED);
    SPL_REQUIRE(!((enable != 0U) && ((it_mask & USART_IT_FIFO_ALL) != 0U) &&
                  ((instance->CR1 & USART_CR1_FIFOEN) == 0U)),
                SPL_ERR_STATE); /* FIFO interrupt without FIFO: CR1 31:30 reserved (48.8.2) */
    m1 |= ((it_mask & USART_IT_RXNE) != 0U) ? USART_CR1_RXNEIE_RXFNEIE : 0U;
    m1 |= ((it_mask & USART_IT_TXE) != 0U) ? USART_CR1_TXEIE_TXFNFIE : 0U;
    m1 |= ((it_mask & USART_IT_TC) != 0U) ? USART_CR1_TCIE : 0U;
    m1 |= ((it_mask & USART_IT_IDLE) != 0U) ? USART_CR1_IDLEIE : 0U;
    m1 |= ((it_mask & USART_IT_PE) != 0U) ? USART_CR1_PEIE : 0U;
    m1 |= ((it_mask & USART_IT_RTO) != 0U) ? USART_CR1_RTOIE : 0U;
    m1 |= ((it_mask & USART_IT_RXFF) != 0U) ? USART_CR1_RXFFIE : 0U;
    m1 |= ((it_mask & USART_IT_TXFE) != 0U) ? USART_CR1_TXFEIE : 0U;
    m3 |= ((it_mask & USART_IT_ERR) != 0U) ? USART_CR3_EIE : 0U;
    m3 |= ((it_mask & USART_IT_RXFT) != 0U) ? USART_CR3_RXFTIE : 0U;
    m3 |= ((it_mask & USART_IT_TXFT) != 0U) ? USART_CR3_TXFTIE : 0U;
    if (m1 != 0U)
    {
        instance->CR1 = (instance->CR1 & ~m1) | ((enable != 0U) ? m1 : 0U);
    }
    if (m3 != 0U)
    {
        instance->CR3 = (instance->CR3 & ~m3) | ((enable != 0U) ? m3 : 0U);
    }
    return SPL_OK;
}

/* One CR3 request bit; the other bits are kept (review O-2). */
static SPL_Status Usart_Cr3Bit(USART_TypeDef *u, uint8_t enable, uint32_t bit, uint32_t ue0_only)
{
    uint32_t cr3;

    SPL_REQUIRE(Usart_Valid(u) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(enable <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(Usart_IsLp(u) == 0U, SPL_ERR_UNSUPPORTED); /* LPUART1 DMA is BDMA (v0.4) */
    cr3 = u->CR3;
    if ((ue0_only != 0U) && (((cr3 & bit) != 0U) == (enable != 0U)))
    {
        return SPL_OK; /* DDRE unchanged: no write */
    }
    SPL_REQUIRE(!((ue0_only != 0U) && ((u->CR1 & USART_CR1_UE) != 0U)),
                SPL_ERR_STATE); /* DDRE only with UE = 0 (RM0433 48.8.4) */
    u->CR3 = (cr3 & ~bit) | ((enable != 0U) ? bit : 0U);
    return SPL_OK;
}

SPL_Status USART_DmaTxConfig(USART_TypeDef *instance, uint8_t enable)
{
    return Usart_Cr3Bit(instance, enable, USART_CR3_DMAT, 0U);
}

SPL_Status USART_DmaRxConfig(USART_TypeDef *instance, uint8_t enable)
{
    return Usart_Cr3Bit(instance, enable, USART_CR3_DMAR, 0U);
}

SPL_Status USART_DdreConfig(USART_TypeDef *instance, uint8_t enable)
{
    return Usart_Cr3Bit(instance, enable, USART_CR3_DDRE, 1U);
}
