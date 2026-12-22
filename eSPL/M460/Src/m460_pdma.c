/* PDMA driver, see Inc/m460_pdma.h and Docs/v0.1_PDMA_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_pdma.h"
#include "m460_priv.h"

M460_STATIC_ASSERT(sizeof(DSCT_T) == 0x10U, pdma_descriptor_stride);

#define PDMA_OPMODE_IDLE 0U
#define PDMA_OPMODE_BASIC 1U
#define PDMA_ADDRESS_FIXED 3U
#define PDMA_REQUEST_LAST PDMA_REQUEST_SPI10_RX
#define PDMA_PRESCALER_MAX 7U
#define PDMA_TIMEOUT_MAX 0xFFFFU
#define PDMA_REQTOF_POS 8U /* PDMA_INTSTS[8 + n] = time-out flag of channel n */

/* 1 when pdma is a controller of the device and the channel exists. Pure. */
static uint32_t PDMA_ChannelValid(const PDMA_T *pdma, uint32_t channel)
{
    uintptr_t address = (uintptr_t)pdma;

    return (((address == (uintptr_t)PDMA0_BASE) || (address == (uintptr_t)PDMA1_BASE)) &&
            (channel < PDMA_CHANNEL_COUNT))
               ? 1U
               : 0U;
}

static uint32_t PDMA_ClockOn(const PDMA_T *pdma)
{
    uint32_t bit = ((uintptr_t)pdma == (uintptr_t)PDMA0_BASE) ? CLK_AHBCLK0_PDMA0CKEN_Msk
                                                              : CLK_AHBCLK0_PDMA1CKEN_Msk;

    return ((CLK->AHBCLK0 & bit) != 0U) ? 1U : 0U;
}

/* 1 when the request number is assigned to a source. */
static uint32_t PDMA_RequestValid(uint32_t request)
{
    /* Reserved in the REQSRC table of TRM Rev 1.03: 1, 18, 19, 65; I2C2..I2C4 (42, 43, 75..78)
     * have no PDMA (TRM I2C: only I2C0 / I2C1). The vendor header also names 110..117 (BMC),
     * which the table does not list (CCL-2 rerun DMA-12). */
    return ((request <= PDMA_REQUEST_LAST) && (request != 1U) && (request != 18U) &&
            (request != 19U) && (request != 42U) && (request != 43U) && (request != 65U) &&
            ((request < 75U) || (request > 78U)))
               ? 1U
               : 0U;
}

static uint32_t PDMA_ConfigValid(const PDMA_ChannelInitTypeDef *cfg)
{
    if ((PDMA_RequestValid(cfg->request) == 0U) || (cfg->itemWidth > PDMA_ITEM_32BIT) ||
        (cfg->burst > PDMA_BURST_ITEMS_1) || (cfg->sourceIncrement > 1U) ||
        (cfg->destinationIncrement > 1U) || (cfg->fixedPriority > 1U))
    {
        return 0U;
    }
    /* TRM DAINC / SAINC: no fixed address in memory to memory transfers */
    return ((cfg->request != PDMA_REQUEST_MEMORY) ||
            ((cfg->sourceIncrement != 0U) && (cfg->destinationIncrement != 0U)))
               ? 1U
               : 0U;
}

/* Descriptor control word: idle, count 0. A peripheral request moves one item (single type). */
static uint32_t PDMA_ControlWord(const PDMA_ChannelInitTypeDef *cfg)
{
    uint32_t ctl = (uint32_t)cfg->itemWidth << PDMA_DSCT_CTL_TXWIDTH_Pos;

    if (cfg->sourceIncrement == 0U)
    {
        ctl |= PDMA_ADDRESS_FIXED << PDMA_DSCT_CTL_SAINC_Pos;
    }
    if (cfg->destinationIncrement == 0U)
    {
        ctl |= PDMA_ADDRESS_FIXED << PDMA_DSCT_CTL_DAINC_Pos;
    }
    if (cfg->request == PDMA_REQUEST_MEMORY)
    {
        ctl |= (uint32_t)cfg->burst << PDMA_DSCT_CTL_BURSIZE_Pos;
    }
    else
    {
        ctl |= (uint32_t)PDMA_DSCT_CTL_TXTYPE_Msk;
    }
    return ctl;
}

/* Request source register of a channel: PDMA_REQSEL0_3 .. 12_15, four channels each. */
static volatile uint32_t *PDMA_RequestRegister(PDMA_T *pdma, uint32_t channel)
{
    return (volatile uint32_t *)((uintptr_t)&pdma->REQSEL0_3 + (channel & 0xCU));
}

static uint32_t PDMA_RequestRead(PDMA_T *pdma, uint32_t channel)
{
    return (*PDMA_RequestRegister(pdma, channel) >> ((channel & 3U) * 8U)) & 0x7FU;
}

static void PDMA_RequestWrite(PDMA_T *pdma, uint32_t channel, uint32_t request)
{
    volatile uint32_t *reg = PDMA_RequestRegister(pdma, channel);
    uint32_t shift = (channel & 3U) * 8U;

    *reg = (*reg & ~(0x7FU << shift)) | (request << shift);
}

/* CHCTL is the only enable register of the channels and has no set / clear form. A
 * PDMA_StopTransfer of another channel in an interrupt (CHRST clears its CHCTL bit) between the
 * read and the write would be undone: the read-modify-write runs with interrupts masked, and
 * PRIMASK is restored, not cleared (full CCL-2 F-03). */
static void PDMA_EnableWrite(PDMA_T *pdma, uint32_t bit, uint32_t on)
{
    uint32_t primask = __get_PRIMASK();

    __disable_irq();
    if (on != 0U)
    {
        pdma->CHCTL |= bit;
    }
    else
    {
        pdma->CHCTL &= ~bit;
    }
    __set_PRIMASK(primask);
}

/* Interrupt, time-out and time-out interrupt of the channel off. */
static void PDMA_EnablesOff(PDMA_T *pdma, uint32_t bit)
{
    pdma->INTEN &= ~bit;
    pdma->TOUTIEN &= ~bit;
    pdma->TOUTEN &= ~bit;
}

/* The four flags of the channel; the time-out must be off. */
static void PDMA_FlagsClearAll(PDMA_T *pdma, uint32_t bit)
{
    pdma->INTSTS = bit << PDMA_REQTOF_POS;
    pdma->ABTSTS = bit;
    pdma->ALIGN = bit;
    pdma->TDSTS = bit;
}

/* 1 when the last address of the block stays inside the 32-bit address space. */
static uint32_t PDMA_RangeValid(uint32_t address, uint32_t fixed, uint32_t count, uint32_t shift)
{
    uint32_t span = (fixed != 0U) ? 0U : ((count - 1U) << shift);

    return (address <= (0xFFFFFFFFU - span)) ? 1U : 0U;
}

SPL_Status PDMA_StructInit(PDMA_ChannelInitTypeDef *cfg)
{
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    cfg->request = PDMA_REQUEST_MEMORY;
    cfg->itemWidth = PDMA_ITEM_32BIT;
    cfg->sourceIncrement = 1U;
    cfg->destinationIncrement = 1U;
    cfg->burst = PDMA_BURST_ITEMS_16;
    cfg->fixedPriority = 0U;
    return SPL_OK;
}

SPL_Status PDMA_ChannelInit(PDMA_T *pdma, uint32_t channel, const PDMA_ChannelInitTypeDef *cfg)
{
    DSCT_T *dsct;
    uint32_t bit;
    uint32_t ctl;

    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    if (PDMA_ChannelValid(pdma, channel) == 0U)
    {
        return SPL_ERR_PARAM; /* controller and channel form the register address */
    }
    if (PDMA_ConfigValid(cfg) == 0U)
    {
        return SPL_ERR_PARAM; /* reserved code or a field of its neighbour */
    }
    SPL_REQUIRE(PDMA_ClockOn(pdma) != 0U, SPL_ERR_STATE);
    dsct = &pdma->DSCT[channel];
    bit = 1U << channel;
    if ((pdma->TRGSTS & bit) != 0U)
    {
        return SPL_BUSY; /* a request is being served */
    }
    /* The descriptor is random after a reset: OPMODE counts only while the channel is on. */
    if (((pdma->CHCTL & bit) != 0U) && ((dsct->CTL & PDMA_DSCT_CTL_OPMODE_Msk) != PDMA_OPMODE_IDLE))
    {
        return SPL_BUSY; /* block armed or running */
    }

    ctl = PDMA_ControlWord(cfg);
    PDMA_EnableWrite(pdma, bit, 0U);
    PDMA_EnablesOff(pdma, bit);
    dsct->CTL = ctl;
    PDMA_RequestWrite(pdma, channel, cfg->request);
    if (cfg->fixedPriority != 0U)
    {
        pdma->PRISET = bit;
    }
    else
    {
        pdma->PRICLR = bit;
    }
    PDMA_FlagsClearAll(pdma, bit);
    if ((dsct->CTL != ctl) || (PDMA_RequestRead(pdma, channel) != cfg->request))
    {
        return SPL_ERR_HW; /* channel stays off */
    }
    PDMA_EnableWrite(pdma, bit, 1U);
    if ((pdma->CHCTL & bit) == 0U)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status PDMA_ChannelDeInit(PDMA_T *pdma, uint32_t channel)
{
    DSCT_T *dsct;
    uint32_t bit;

    if (PDMA_ChannelValid(pdma, channel) == 0U)
    {
        return SPL_ERR_PARAM;
    }
    SPL_REQUIRE(PDMA_ClockOn(pdma) != 0U, SPL_ERR_STATE);
    dsct = &pdma->DSCT[channel];
    bit = 1U << channel;
    pdma->CHRST = bit; /* not PAUSE: see PDMA_StopTransfer */
    if ((pdma->TRGSTS & bit) != 0U)
    {
        return SPL_BUSY; /* the current item is still moving: the buffer is in use */
    }
    PDMA_EnableWrite(pdma, bit, 0U);
    PDMA_EnablesOff(pdma, bit);
    PDMA_RequestWrite(pdma, channel, PDMA_REQUEST_MEMORY);
    dsct->CTL = 0U;
    pdma->PRICLR = bit;
    PDMA_FlagsClearAll(pdma, bit);
    return SPL_OK;
}

SPL_Status PDMA_StartTransfer(PDMA_T *pdma, uint32_t channel, uint32_t source, uint32_t destination,
                              uint32_t count)
{
    DSCT_T *dsct;
    uint32_t bit;
    uint32_t ctl;
    uint32_t shift;

    if (PDMA_ChannelValid(pdma, channel) == 0U)
    {
        return SPL_ERR_PARAM;
    }
    if ((count == 0U) || (count > PDMA_ITEMS_MAX))
    {
        return SPL_ERR_PARAM; /* the 16-bit field would wrap to 65536 or to a short block */
    }
    SPL_REQUIRE(PDMA_ClockOn(pdma) != 0U, SPL_ERR_STATE);
    dsct = &pdma->DSCT[channel];
    bit = 1U << channel;
    if ((pdma->CHCTL & bit) == 0U)
    {
        return SPL_ERR_STATE; /* a request to a disabled channel is ignored */
    }
    ctl = dsct->CTL;
    if ((ctl & PDMA_DSCT_CTL_OPMODE_Msk) != PDMA_OPMODE_IDLE)
    {
        return SPL_BUSY;
    }
    if (((pdma->TDSTS | pdma->ABTSTS | pdma->ALIGN) & bit) != 0U)
    {
        return SPL_ERR_STATE; /* old flag: the new block would look finished */
    }
    shift = (ctl & PDMA_DSCT_CTL_TXWIDTH_Msk) >> PDMA_DSCT_CTL_TXWIDTH_Pos;
    if (((source | destination) & ((1U << shift) - 1U)) != 0U)
    {
        return SPL_ERR_PARAM;
    }
    if (PDMA_RangeValid(source, ctl & PDMA_DSCT_CTL_SAINC_Msk, count, shift) == 0U)
    {
        return SPL_ERR_PARAM;
    }
    if (PDMA_RangeValid(destination, ctl & PDMA_DSCT_CTL_DAINC_Msk, count, shift) == 0U)
    {
        return SPL_ERR_PARAM;
    }

    dsct->SA = source;
    dsct->DA = destination;
    __DMB(); /* the program's writes to the source buffer come before the start */
    dsct->CTL = (ctl & ~PDMA_DSCT_CTL_TXCNT_Msk) | ((count - 1U) << PDMA_DSCT_CTL_TXCNT_Pos) |
                PDMA_OPMODE_BASIC;
    if (PDMA_RequestRead(pdma, channel) == PDMA_REQUEST_MEMORY)
    {
        pdma->SWREQ = bit;
    }
    return SPL_OK;
}

SPL_Status PDMA_StopTransfer(PDMA_T *pdma, uint32_t channel)
{
    uint32_t bit;

    if (PDMA_ChannelValid(pdma, channel) == 0U)
    {
        return SPL_ERR_PARAM;
    }
    SPL_REQUIRE(PDMA_ClockOn(pdma) != 0U, SPL_ERR_STATE);
    bit = 1U << channel;
    if ((pdma->ABTSTS & bit) != 0U)
    {
        /* target abort: the request source is set to 0 (TRM PDMA_ABTSTS note 1), else the
         * peripheral request stays connected to a dead channel */
        PDMA_RequestWrite(pdma, channel, PDMA_REQUEST_MEMORY);
    }
    /* Single write: no other channel is affected. PAUSE also disables the channel, but leaves the
     * cut block inside the controller: the next block then reports DONE without data in the
     * destination (board, HW-021). CHRST works only while the channel is enabled. */
    pdma->CHRST = bit;
    if ((pdma->TRGSTS & bit) != 0U)
    {
        return SPL_BUSY;
    }
    if ((pdma->CHCTL & bit) != 0U)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status PDMA_GetRemaining(PDMA_T *pdma, uint32_t channel, uint32_t *count)
{
    uint32_t ctl;

    SPL_REQUIRE(count != NULL, SPL_ERR_PARAM);
    if (PDMA_ChannelValid(pdma, channel) == 0U)
    {
        return SPL_ERR_PARAM;
    }
    SPL_REQUIRE(PDMA_ClockOn(pdma) != 0U, SPL_ERR_STATE);
    ctl = pdma->DSCT[channel].CTL; /* one read: mode and count belong together */
    if ((ctl & PDMA_DSCT_CTL_OPMODE_Msk) == PDMA_OPMODE_IDLE)
    {
        *count = 0U;
    }
    else
    {
        *count = (ctl >> PDMA_DSCT_CTL_TXCNT_Pos) + 1U;
    }
    return SPL_OK;
}

SPL_Status PDMA_GetFlags(PDMA_T *pdma, uint32_t channel, uint32_t *flags)
{
    uint32_t value;

    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    if (PDMA_ChannelValid(pdma, channel) == 0U)
    {
        return SPL_ERR_PARAM;
    }
    SPL_REQUIRE(PDMA_ClockOn(pdma) != 0U, SPL_ERR_STATE);
    value = (pdma->TDSTS >> channel) & 1U;
    value |= ((pdma->ABTSTS >> channel) & 1U) << 1;
    value |= ((pdma->ALIGN >> channel) & 1U) << 2;
    value |= ((pdma->INTSTS >> (PDMA_REQTOF_POS + channel)) & 1U) << 3;
    *flags = value;
    return SPL_OK;
}

SPL_Status PDMA_ClearFlags(PDMA_T *pdma, uint32_t channel, uint32_t flags)
{
    uint32_t bit;

    if (flags == 0U)
    {
        return SPL_ERR_PARAM; /* nothing would happen */
    }
    if (PDMA_ChannelValid(pdma, channel) == 0U)
    {
        return SPL_ERR_PARAM;
    }
    if ((flags & ~PDMA_FLAGS_ALL) != 0U)
    {
        return SPL_ERR_PARAM;
    }
    SPL_REQUIRE(PDMA_ClockOn(pdma) != 0U, SPL_ERR_STATE);
    bit = 1U << channel;
    if (((flags & PDMA_FLAG_TIMEOUT) != 0U) && ((pdma->TOUTEN & bit) != 0U))
    {
        return SPL_ERR_STATE; /* TRM REQTOFn: time-out off before the flag is cleared */
    }
    if ((flags & PDMA_FLAG_DONE) != 0U)
    {
        pdma->TDSTS = bit;
    }
    if ((flags & PDMA_FLAG_ABORT) != 0U)
    {
        pdma->ABTSTS = bit;
    }
    if ((flags & PDMA_FLAG_ALIGN) != 0U)
    {
        pdma->ALIGN = bit;
    }
    if ((flags & PDMA_FLAG_TIMEOUT) != 0U)
    {
        pdma->INTSTS = bit << PDMA_REQTOF_POS;
    }
    (void)pdma->INTSTS; /* read-back: the request is gone before the handler returns */
    return SPL_OK;
}

SPL_Status PDMA_InterruptConfig(PDMA_T *pdma, uint32_t channel, uint32_t enable)
{
    uint32_t bit;

    if (PDMA_ChannelValid(pdma, channel) == 0U)
    {
        return SPL_ERR_PARAM;
    }
    if (enable > 1U)
    {
        return SPL_ERR_PARAM;
    }
    SPL_REQUIRE(PDMA_ClockOn(pdma) != 0U, SPL_ERR_STATE);
    bit = 1U << channel;
    if (enable != 0U)
    {
        pdma->INTEN |= bit;
        pdma->TOUTIEN |= bit;
    }
    else
    {
        pdma->INTEN &= ~bit;
        pdma->TOUTIEN &= ~bit;
        (void)pdma->TOUTIEN; /* read-back: no new request after the return */
    }
    return SPL_OK;
}

SPL_Status PDMA_TimeoutConfig(PDMA_T *pdma, uint32_t channel, uint32_t prescaler, uint32_t count)
{
    volatile uint32_t *reg;
    uint32_t bit;
    uint32_t shift;

    if (PDMA_ChannelValid(pdma, channel) == 0U)
    {
        return SPL_ERR_PARAM;
    }
    if ((prescaler > PDMA_PRESCALER_MAX) || (count > PDMA_TIMEOUT_MAX))
    {
        return SPL_ERR_PARAM; /* would spill into the field of the next channel */
    }
    SPL_REQUIRE(PDMA_ClockOn(pdma) != 0U, SPL_ERR_STATE);
    if ((count != 0U) && (PDMA_RequestRead(pdma, channel) == PDMA_REQUEST_MEMORY))
    {
        return SPL_ERR_STATE; /* would never fire */
    }
    bit = 1U << channel;
    pdma->TOUTEN &= ~bit;
    pdma->INTSTS = bit << PDMA_REQTOF_POS;
    if (count != 0U)
    {
        reg = (volatile uint32_t *)((uintptr_t)&pdma->TOC0_1 + ((channel >> 1) * 4U));
        shift = (channel & 1U) * 16U;
        *reg = (*reg & ~(0xFFFFU << shift)) | (count << shift);
        reg = (channel < 8U) ? &pdma->TOUTPSC0_7 : &pdma->TOUTPSC8_15;
        shift = (channel & 7U) * 4U;
        *reg = (*reg & ~(0x7U << shift)) | (prescaler << shift);
        pdma->TOUTEN |= bit;
    }
    return SPL_OK;
}
