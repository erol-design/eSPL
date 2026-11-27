/* I2C driver, controller mode (Docs/v0.4_I2C_CONTRACT.md). No static state, no waits.
 *
 * Port source (METHOD section 8): eSPL G4 Src/stm32g4_i2c.c (v0.10 long transfers: chunking, gates,
 * ReloadService, TimeoutConfig); the H7 I2C is the same v2 IP (RM0433 section 47). Every instance
 * guard of the G4 file was dropped: H743 CMSIS defines I2C1..I2C4 and the list is checked with
 * IS_I2C_ALL_INSTANCE. The G4 target / SMBus half (v0.17) is not ported (SCOPE). New in H7: the
 * first byte of a write is loaded before START (ES0392 2.19.9), the 10 bit / long read revision
 * check (2.19.1 / 2.19.5), Init / Enable / Disable / Abort split, flag API in the SPI style. */
#define SPL_LIBRARY_BUILD 1
#include "stm32h7_i2c.h"
#include "stm32h7_dbgmcu.h"

#define I2C_CHUNK_MAX 255U
/* CR2 set-only command bits: a read-modify-write never copies a read-back 1 into them (KSM-34). */
#define I2C_CR2_COMMANDS (I2C_CR2_START | I2C_CR2_STOP | I2C_CR2_NACK | I2C_CR2_PECBYTE)
/* Errors that end a controller transfer. BERR is left out: ERRATA ES0392 2.19.4 (spurious in
 * controller mode, the transfer continues). OVR / PECERR cannot occur here (target mode / PEC off),
 * kept for safety. */
#define I2C_XFER_ABORT (I2C_ERRORS_ALL & ~I2C_ISR_BERR)
/* Flags whose clearing flushes TXDR: the controller transfer is over (NOT BERR). */
#define I2C_FLUSH_FLAGS (I2C_ISR_NACKF | I2C_ISR_ARLO | I2C_ISR_TIMEOUT)
#define I2C_XFER_ALL (I2C_XFER_READ | I2C_XFER_AUTOEND | I2C_XFER_ADDR10 | I2C_XFER_HEAD10R)
/* Reserved bits of TIMEOUTR: 14:13 and 30:28 (RM0433 47.9.6). */
#define I2C_TIMEOUTR_VALID                                                                         \
    (I2C_TIMEOUTR_TIMEOUTA | I2C_TIMEOUTR_TIDLE | I2C_TIMEOUTR_TIMOUTEN | I2C_TIMEOUTR_TIMEOUTB |  \
     I2C_TIMEOUTR_TEXTEN)
#define I2C_TIMEOUTR_ENABLES (I2C_TIMEOUTR_TIMOUTEN | I2C_TIMEOUTR_TEXTEN)
#define I2C_TIMINGR_RESERVED 0x0F000000UL

/* ICR bit k clears ISR bit k (RM0433 47.9.8); ClearFlags writes ICR with ISR bit positions. */
typedef char
    i2c_icr_matches_isr[((I2C_ICR_NACKCF == I2C_ISR_NACKF) && (I2C_ICR_STOPCF == I2C_ISR_STOPF) &&
                         (I2C_ICR_BERRCF == I2C_ISR_BERR) && (I2C_ICR_ARLOCF == I2C_ISR_ARLO) &&
                         (I2C_ICR_OVRCF == I2C_ISR_OVR) && (I2C_ICR_PECCF == I2C_ISR_PECERR) &&
                         (I2C_ICR_TIMOUTCF == I2C_ISR_TIMEOUT))
                            ? 1
                            : -1];
/* The chunk size fits CR2.NBYTES exactly. */
typedef char
    i2c_chunk_fits_nbytes[(I2C_CHUNK_MAX == (I2C_CR2_NBYTES_Msk >> I2C_CR2_NBYTES_Pos)) ? 1 : -1];

static uint32_t I2c_Valid(const I2C_TypeDef *i)
{
    return ((i != (const I2C_TypeDef *)0) && IS_I2C_ALL_INSTANCE(i)) ? 1U : 0U;
}

/* Address / options / length rules shared by StartTransfer and RestartTransfer. */
static uint32_t I2c_ArgsValid(uint16_t address, uint32_t options, uint32_t length, uint32_t restart)
{
    /* 10 bit target: 0..0x3FF; 7 bit target: 0..0x7F. */
    const uint32_t address_max = ((options & I2C_XFER_ADDR10) != 0U) ? 0x3FFU : 0x7FU;
    uint32_t valid = 1U;

    if (((options & ~I2C_XFER_ALL) != 0U) || (length == 0U) || ((uint32_t)address > address_max))
    {
        valid = 0U;
    }
    /* HEAD10R: 10 bit read after a write to the same target, repeated START only (RM0433 47.4.9).
     */
    if (((options & I2C_XFER_HEAD10R) != 0U) &&
        ((restart == 0U) || ((options & I2C_XFER_ADDR10) == 0U) ||
         ((options & I2C_XFER_READ) == 0U)))
    {
        valid = 0U;
    }
    return valid;
}

/* 1 when the transfer needs the revision check: 10 bit address (ES0392 2.19.1) or a read that uses
 * RELOAD (2.19.5). Both are Y/W (0x1003) only; the revision check turns them into UNSUPPORTED
 * there. */
static uint32_t I2c_NeedsRevCheck(uint32_t options, uint32_t length)
{
    return (((options & I2C_XFER_ADDR10) != 0U) ||
            (((options & I2C_XFER_READ) != 0U) && (length > I2C_CHUNK_MAX)))
               ? 1U
               : 0U;
}

/* 1 when the first byte must already be loaded (ES0392 2.19.9): write phase and TXDR still empty.
 */
static uint32_t I2c_FirstByteMissing(uint32_t options, uint32_t isr)
{
    return (((options & I2C_XFER_READ) == 0U) && ((isr & I2C_ISR_TXE) != 0U)) ? 1U : 0U;
}

/* 1 when a read would start with RXNE = 1: a byte of the previous read phase was never taken from
 * RXDR (RM0433 47.9.7: RXNE clears only by the RXDR read or PE = 0), the first TryRead would return
 * it. */
static uint32_t I2c_StaleRx(uint32_t options, uint32_t isr)
{
    return (((options & I2C_XFER_READ) != 0U) && ((isr & I2C_ISR_RXNE) != 0U)) ? 1U : 0U;
}

/* First chunk CR2 image (START included); fills the caller owned bookkeeping. Called only after
 * every check has passed. */
static uint32_t I2c_FirstChunk(I2C_TransferTypeDef *xfer, uint16_t address, uint32_t options,
                               uint32_t length)
{
    uint32_t cr2;
    uint32_t chunk;

    if ((options & I2C_XFER_ADDR10) != 0U)
    {
        cr2 = ((uint32_t)address & I2C_CR2_SADD) | I2C_CR2_ADD10;
        if ((options & I2C_XFER_HEAD10R) != 0U)
        {
            cr2 |= I2C_CR2_HEAD10R;
        }
    }
    else
    {
        cr2 = (uint32_t)address << 1U;
    }
    if ((options & I2C_XFER_READ) != 0U)
    {
        cr2 |= I2C_CR2_RD_WRN;
    }
    xfer->autoend = ((options & I2C_XFER_AUTOEND) != 0U) ? 1U : 0U;
    if (length > I2C_CHUNK_MAX)
    {
        /* NBYTES = 0xFF, RELOAD = 1; AUTOEND has no effect with RELOAD = 1 and is applied on the
         * last chunk. */
        chunk = I2C_CHUNK_MAX;
        cr2 |= I2C_CR2_RELOAD;
    }
    else
    {
        chunk = length;
        if (xfer->autoend != 0U)
        {
            cr2 |= I2C_CR2_AUTOEND;
        }
    }
    xfer->remaining = length - chunk;
    return cr2 | (chunk << I2C_CR2_NBYTES_Pos) | I2C_CR2_START;
}

SPL_Status I2C_Init(I2C_TypeDef *instance, const I2C_InitTypeDef *cfg)
{
    uint32_t cr1;

    SPL_REQUIRE(I2c_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != (const I2C_InitTypeDef *)0, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->timingr != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->timingr & I2C_TIMINGR_RESERVED) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->digital_filter <= 15U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->analog_filter_off <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->reserved[0] == 0U) && (cfg->reserved[1] == 0U), SPL_ERR_PARAM);
    /* Filters and TIMINGR need PE = 0. */
    SPL_REQUIRE((instance->CR1 & I2C_CR1_PE) == 0U, SPL_ERR_STATE);

    cr1 = ((uint32_t)cfg->digital_filter << I2C_CR1_DNF_Pos);
    if (cfg->analog_filter_off != 0U)
    {
        cr1 |= I2C_CR1_ANFOFF;
    }
    /* Order: CR1 first (no interrupt / DMA request may fire while the rest changes), TIMINGR last
     * (Enable takes TIMINGR != 0 as "initialized"). PE = 0 throughout. */
    instance->CR1 = cr1;
    instance->CR2 = 0U;
    instance->OAR1 = 0U;
    instance->OAR2 = 0U;
    instance->TIMEOUTR = 0U;
    instance->TIMINGR = cfg->timingr;
    return SPL_OK;
}

SPL_Status I2C_Enable(I2C_TypeDef *instance)
{
    SPL_REQUIRE(I2c_Valid(instance) != 0U, SPL_ERR_PARAM);
    if ((instance->CR1 & I2C_CR1_PE) != 0U)
    {
        return SPL_OK;
    }
    SPL_REQUIRE(instance->TIMINGR != 0U, SPL_ERR_STATE);
    instance->CR1 = instance->CR1 | I2C_CR1_PE; /* CR1 has no W1C / trigger bit: RMW is safe */
    return SPL_OK;
}

SPL_Status I2C_Disable(I2C_TypeDef *instance)
{
    uint32_t start;
    uint32_t isr;

    SPL_REQUIRE(I2c_Valid(instance) != 0U, SPL_ERR_PARAM);
    if ((instance->CR1 & I2C_CR1_PE) == 0U)
    {
        return SPL_OK;
    }
    start = instance->CR2 &
            I2C_CR2_START; /* CR2 before ISR (START = 0 then implies BUSY = 1 was seen) */
    isr = instance->ISR;
    if (((isr & I2C_ISR_BUSY) != 0U) || (start != 0U))
    {
        return SPL_BUSY; /* transfer in flight or START waiting for the bus */
    }
    if ((isr & I2C_ERRORS_ALL) != 0U)
    {
        return SPL_ERR_HW; /* PE = 0 would reset the flags: capture and clear first */
    }
    instance->CR1 = instance->CR1 & ~I2C_CR1_PE; /* RM0433 47.4.6 step 1 */
    if ((instance->CR1 & I2C_CR1_PE) != 0U)      /* step 2: PE low before any later Enable */
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status I2C_Abort(I2C_TypeDef *instance)
{
    SPL_REQUIRE(I2c_Valid(instance) != 0U, SPL_ERR_PARAM);
    instance->CR1 = instance->CR1 & ~I2C_CR1_PE; /* RM0433 47.4.6 step 1 (deliberate cut) */
    if ((instance->CR1 & I2C_CR1_PE) != 0U)      /* step 2 */
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status I2C_WriteFirstByte(I2C_TypeDef *instance, uint8_t byte)
{
    uint32_t start;
    uint32_t isr;

    SPL_REQUIRE(I2c_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((instance->CR1 & I2C_CR1_PE) != 0U, SPL_ERR_STATE);
    start = instance->CR2 & I2C_CR2_START;
    isr = instance->ISR;
    SPL_REQUIRE(start == 0U, SPL_ERR_STATE);
    /* The error result comes before the TXE / TXIS checks: after an address NACK the preloaded
     * byte stays in TXDR (TXE = 0, NACKF = 1). That state is a bus event, not a caller mistake, so
     * every level reports it the same way (ERR_HW). BERR is not part of the check (2.19.4: the
     * transfer continues and clearing BERR does not flush TXDR); a stale BERR is seen by the fresh
     * START gate. */
    if ((isr & I2C_XFER_ABORT) != 0U)
    {
        return SPL_ERR_HW; /* clearing the flag would flush the byte */
    }
    SPL_REQUIRE((isr & I2C_ISR_TXE) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE((isr & I2C_ISR_TXIS) == 0U, SPL_ERR_STATE);
    instance->TXDR = byte;
    return SPL_OK;
}

SPL_Status I2C_StartTransfer(I2C_TypeDef *instance, I2C_TransferTypeDef *xfer, uint16_t address,
                             uint32_t options, uint32_t length)
{
    uint32_t start;
    uint32_t isr;

    SPL_REQUIRE(I2c_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(xfer != (I2C_TransferTypeDef *)0, SPL_ERR_PARAM);
    SPL_REQUIRE(I2c_ArgsValid(address, options, length, 0U) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((instance->CR1 & I2C_CR1_PE) != 0U, SPL_ERR_STATE);
    /* CR2.START is read before ISR (G4 v0.11.1): START = 0 then guarantees that ISR already shows
     * BUSY = 1 for a START that was pending. */
    start = instance->CR2 & I2C_CR2_START;
    isr = instance->ISR;
    /* Code review D-1: the error result comes before the sequence validations, so the same bus
     * state (for example a NACK that left TXE = 0 or TCR set) is reported as ERR_HW at every level;
     * BERR is included: a stale flag is seen before a new transfer (ES0392 2.19.4). */
    if ((isr & I2C_ERRORS_ALL) != 0U)
    {
        return SPL_ERR_HW;
    }
    /* TC / TCR: the previous transfer still holds the bus (BUSY never clears by itself). */
    SPL_REQUIRE((isr & (I2C_ISR_TC | I2C_ISR_TCR)) == 0U, SPL_ERR_STATE);
    /* ERRATA ES0392 2.19.9: the first byte must be in TXDR before START. */
    SPL_REQUIRE(I2c_FirstByteMissing(options, isr) == 0U, SPL_ERR_STATE);
    if (I2c_NeedsRevCheck(options, length) != 0U)
    {
        const SPL_Status st = DBGMCU_CheckRevision(); /* ES0392 2.19.1 / 2.19.5: Y/W only */
        if (st != SPL_OK)
        {
            return st;
        }
    }
    /* A read starts with RXDR empty: a byte left by the previous read would be returned first. It
     * is checked after the error result: a failed transfer leaves RXNE behind (I2C_ClearFlags of
     * the ending flag flushes it), that case reports ERR_HW at every level. */
    SPL_REQUIRE(I2c_StaleRx(options, isr) == 0U, SPL_ERR_STATE);
    /* SADD / ADD10 / RD_WRN / NBYTES must not change while START is set: a START waiting for the
     * bus is BUSY. */
    if (((isr & I2C_ISR_BUSY) != 0U) || (start != 0U))
    {
        return SPL_BUSY;
    }
    instance->ICR = I2C_ICR_STOPCF; /* stale STOPF of the previous transfer */
    instance->CR2 = I2c_FirstChunk(xfer, address, options, length);
    return SPL_OK;
}

SPL_Status I2C_RestartTransfer(I2C_TypeDef *instance, I2C_TransferTypeDef *xfer, uint16_t address,
                               uint32_t options, uint32_t length)
{
    uint32_t start;
    uint32_t isr;

    SPL_REQUIRE(I2c_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(xfer != (I2C_TransferTypeDef *)0, SPL_ERR_PARAM);
    SPL_REQUIRE(I2c_ArgsValid(address, options, length, 1U) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((instance->CR1 & I2C_CR1_PE) != 0U, SPL_ERR_STATE);
    start = instance->CR2 & I2C_CR2_START;
    isr = instance->ISR;
    if ((isr & I2C_XFER_ABORT) != 0U)
    {
        return SPL_ERR_HW; /* ERRATA ES0392 2.19.4: BERR alone does not abort a repeated START */
    }
    if ((isr & I2C_ISR_TC) == 0U)
    {
        /* TC can still set: START pending, or the transfer runs. It can never set with no transfer
         * on the bus (BUSY = 0), after STOP (STOPF = 1) or with a RELOAD chunk pending (TCR = 1).
         */
        /* Code review D-2: BUSY / STOPF are hardware bits (a real BERR can drop BUSY), so this is a
         * result at every level; FAST used to poll WOULD_BLOCK forever here. */
        if (!((start != 0U) ||
              (((isr & I2C_ISR_BUSY) != 0U) && ((isr & (I2C_ISR_STOPF | I2C_ISR_TCR)) == 0U))))
        {
            return SPL_ERR_STATE;
        }
        return SPL_WOULD_BLOCK;
    }
    SPL_REQUIRE(I2c_FirstByteMissing(options, isr) == 0U, SPL_ERR_STATE); /* ES0392 2.19.9 */
    /* The last byte of the previous read phase was never taken (I2c_StaleRx). */
    SPL_REQUIRE(I2c_StaleRx(options, isr) == 0U, SPL_ERR_STATE);
    if (I2c_NeedsRevCheck(options, length) != 0U)
    {
        const SPL_Status st = DBGMCU_CheckRevision(); /* ES0392 2.19.1 / 2.19.5 */
        if (st != SPL_OK)
        {
            return st;
        }
    }
    /* Setting START clears TC and sends the repeated START (RM0433 47.4.9). */
    instance->CR2 = I2c_FirstChunk(xfer, address, options, length);
    return SPL_OK;
}

SPL_Status I2C_ReloadService(I2C_TypeDef *instance, I2C_TransferTypeDef *xfer)
{
    uint32_t isr;
    uint32_t cr2;
    uint32_t chunk;

    SPL_REQUIRE(I2c_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(xfer != (I2C_TransferTypeDef *)0, SPL_ERR_PARAM);
    SPL_REQUIRE(xfer->autoend <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE((instance->CR1 & I2C_CR1_PE) != 0U, SPL_ERR_STATE);
    isr = instance->ISR;
    if ((isr & I2C_XFER_ABORT) != 0U)
    {
        return SPL_ERR_HW;
    }
    cr2 = instance->CR2;
    /* Nothing left, or the bookkeeping does not match the hardware (RELOAD = 0: last chunk
     * programmed). */
    SPL_REQUIRE((xfer->remaining != 0U) && ((cr2 & I2C_CR2_RELOAD) != 0U), SPL_ERR_STATE);
    if ((isr & I2C_ISR_TCR) == 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    cr2 &= ~(I2C_CR2_NBYTES | I2C_CR2_RELOAD | I2C_CR2_AUTOEND | I2C_CR2_COMMANDS);
    if (xfer->remaining > I2C_CHUNK_MAX)
    {
        chunk = I2C_CHUNK_MAX;
        cr2 |= I2C_CR2_RELOAD;
    }
    else
    {
        chunk = xfer->remaining; /* last chunk: RELOAD = 0, AUTOEND now */
        if (xfer->autoend != 0U)
        {
            cr2 |= I2C_CR2_AUTOEND;
        }
    }
    xfer->remaining -= chunk;
    instance->CR2 =
        cr2 | (chunk << I2C_CR2_NBYTES_Pos); /* non-zero NBYTES clears TCR, releases SCL */
    return SPL_OK;
}

SPL_Status I2C_TryWrite(I2C_TypeDef *instance, uint8_t byte)
{
    uint32_t isr;

    SPL_REQUIRE(I2c_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((instance->CR1 & I2C_CR1_PE) != 0U, SPL_ERR_STATE);
    isr = instance->ISR;
    if ((isr & I2C_XFER_ABORT) != 0U)
    {
        return SPL_ERR_HW;
    }
    if ((isr & I2C_ISR_TXIS) == 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    instance->TXDR = byte;
    return SPL_OK;
}

SPL_Status I2C_TryRead(I2C_TypeDef *instance, uint8_t *byte)
{
    uint32_t isr;

    SPL_REQUIRE(I2c_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(byte != (uint8_t *)0, SPL_ERR_PARAM);
    SPL_REQUIRE((instance->CR1 & I2C_CR1_PE) != 0U, SPL_ERR_STATE);
    isr = instance->ISR;
    if ((isr & I2C_XFER_ABORT) != 0U)
    {
        return SPL_ERR_HW;
    }
    if ((isr & I2C_ISR_RXNE) == 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    *byte = (uint8_t)instance->RXDR; /* pops RXNE */
    return SPL_OK;
}

SPL_Status I2C_PollTransferComplete(const I2C_TypeDef *instance)
{
    uint32_t isr;

    SPL_REQUIRE(I2c_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((instance->CR1 & I2C_CR1_PE) != 0U, SPL_ERR_STATE);
    isr = instance->ISR;
    if ((isr & I2C_XFER_ABORT) != 0U)
    {
        return SPL_ERR_HW;
    }
    return ((isr & I2C_ISR_TC) != 0U) ? SPL_OK : SPL_BUSY;
}

SPL_Status I2C_PollStop(const I2C_TypeDef *instance)
{
    uint32_t isr;

    SPL_REQUIRE(I2c_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((instance->CR1 & I2C_CR1_PE) != 0U, SPL_ERR_STATE);
    isr = instance->ISR;
    if ((isr & I2C_XFER_ABORT) != 0U)
    {
        return SPL_ERR_HW;
    }
    return ((isr & I2C_ISR_STOPF) != 0U) ? SPL_OK : SPL_BUSY;
}

SPL_Status I2C_Stop(I2C_TypeDef *instance)
{
    SPL_REQUIRE(I2c_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((instance->CR1 & I2C_CR1_PE) != 0U, SPL_ERR_STATE);
    /* Result, every level: BUSY is a bus state. A NACK or a timeout ends the transfer with an
     * automatic STOP (RM0433 47.4.9, 47.4.17), an arbitration loss releases the bus; BUSY drops
     * between the caller's I2C_GetFlags and this call. With BUSY = 0 a STOP bit would stay pending
     * and meet the next START. */
    if ((instance->ISR & I2C_ISR_BUSY) == 0U)
    {
        return SPL_ERR_STATE;
    }
    /* START / STOP / NACK / PECBYTE are set-only commands: never write a read-back 1 to them. */
    instance->CR2 = (instance->CR2 & ~I2C_CR2_COMMANDS) | I2C_CR2_STOP;
    return SPL_OK;
}

SPL_Status I2C_GetFlags(const I2C_TypeDef *instance, uint32_t *flags)
{
    SPL_REQUIRE(I2c_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(flags != (uint32_t *)0, SPL_ERR_PARAM);
    *flags = instance->ISR & I2C_FLAGS_ALL; /* ISR reads have no side effect */
    return SPL_OK;
}

SPL_Status I2C_ClearFlags(I2C_TypeDef *instance, uint32_t flags)
{
    SPL_REQUIRE(I2c_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(flags != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((flags & ~I2C_CLEAR_ALL) == 0U, SPL_ERR_PARAM);
    if (((flags & I2C_FLUSH_FLAGS) != 0U) && ((instance->ISR & I2C_ISR_RXNE) != 0U))
    {
        /* Receive side of the flush: a byte of the failed read would be returned by the first
         * TryRead of the next one. RXNE clears only by the RXDR read (RM0433 47.9.7); the value
         * belongs to the failed transfer and is dropped. */
        (void)instance->RXDR;
    }
    instance->ICR = flags; /* write-one-to-clear, single write, no read-modify-write */
    if ((flags & I2C_FLUSH_FLAGS) != 0U)
    {
        /* RM0433 47.9.7: writing TXE = 1 flushes TXDR (CCL-2 I2C-02c). */
        instance->ISR = I2C_ISR_TXE;
    }
    /* Read back: the clear reaches the peripheral before return (METHOD 1.7). */
    (void)instance->ISR;
    return SPL_OK;
}

SPL_Status I2C_ITConfig(I2C_TypeDef *instance, uint32_t it_mask, uint8_t enable)
{
    SPL_REQUIRE(I2c_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((it_mask & ~I2C_IT_ALL) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(enable <= 1U, SPL_ERR_PARAM);
    instance->CR1 = (instance->CR1 & ~it_mask) | ((enable != 0U) ? it_mask : 0U);
    return SPL_OK;
}

static void I2c_DmaBit(I2C_TypeDef *i, uint32_t bit, uint8_t enable)
{
    i->CR1 = (i->CR1 & ~bit) | ((enable != 0U) ? bit : 0U);
}

SPL_Status I2C_DmaTxConfig(I2C_TypeDef *instance, uint8_t enable)
{
    SPL_REQUIRE(I2c_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(enable <= 1U, SPL_ERR_PARAM);
    I2c_DmaBit(instance, I2C_CR1_TXDMAEN, enable);
    return SPL_OK;
}

SPL_Status I2C_DmaRxConfig(I2C_TypeDef *instance, uint8_t enable)
{
    SPL_REQUIRE(I2c_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(enable <= 1U, SPL_ERR_PARAM);
    I2c_DmaBit(instance, I2C_CR1_RXDMAEN, enable);
    return SPL_OK;
}

SPL_Status I2C_TimeoutConfig(I2C_TypeDef *instance, uint32_t timeoutr)
{
    SPL_REQUIRE(I2c_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((timeoutr & ~I2C_TIMEOUTR_VALID) == 0U, SPL_ERR_PARAM);
    /* TIDLE = 1 (bus idle detection) is out of scope: TIMEOUT would be set on an idle bus. */
    SPL_REQUIRE((timeoutr & I2C_TIMEOUTR_TIDLE) == 0U, SPL_ERR_PARAM);
    if ((instance->ISR & I2C_ISR_BUSY) != 0U)
    {
        return SPL_BUSY;
    }
    /* RM0433 47.9.6: TIMEOUTA / TIDLE are writable only with TIMOUTEN = 0 and TIMEOUTB only with
     * TEXTEN = 0. Disable, write the fields, then enable. */
    instance->TIMEOUTR = instance->TIMEOUTR & ~I2C_TIMEOUTR_ENABLES;
    instance->TIMEOUTR = timeoutr & ~I2C_TIMEOUTR_ENABLES;
    if ((timeoutr & I2C_TIMEOUTR_ENABLES) != 0U)
    {
        instance->TIMEOUTR = timeoutr;
    }
    return SPL_OK;
}
