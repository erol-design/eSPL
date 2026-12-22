/* EMAC driver, see Inc/m460_emac.h and Docs/v0.1_EMAC_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_emac.h"
#include "m460_priv.h"

#define EMAC_STATE_STOPPED 0x454D4101U /* a marker, so that an unset handle is refused */
#define EMAC_STATE_RUNNING 0x454D4102U
#define EMAC_STATE_STOP_TX 0x454D4103U    /* transmit DMA told to stop */
#define EMAC_STATE_STOP_RX 0x454D4104U    /* MAC off, receive FIFO empties */
#define EMAC_STATE_STOP_DMA 0x454D4105U   /* receive DMA told to stop */
#define EMAC_STATE_STOP_FLUSH 0x454D4106U /* transmit FIFO flush */

/* MAC configuration. Bit 15 reads 1 after reset and is kept. */
#define EMAC_CR_BASE 0x00008000U
#define EMAC_CR_RX 0x00000004U
#define EMAC_CR_TX 0x00000008U
#define EMAC_CR_DUPLEX 0x00000800U
#define EMAC_CR_100M 0x00004000U
#define EMAC_CR_LINK (EMAC_CR_DUPLEX | EMAC_CR_100M)

#define EMAC_FILTER_MASK (EMAC_FILTER_ALL | EMAC_FILTER_MULTICAST | EMAC_FILTER_NO_BROADCAST)
#define EMAC_MAC_IRQ_OFF 0x00000208U /* time stamp and wake-up interrupt masked */

/* MDIO address register */
#define EMAC_MII_BUSY 0x00000001U
#define EMAC_MII_WRITE 0x00000002U
#define EMAC_MII_CLOCK_POS 2U
#define EMAC_MII_INDEX_POS 6U
#define EMAC_MII_PHY_POS 11U

/* State register: everything that shows a frame on its way out; fill level of the receive FIFO. */
#define EMAC_DBG_TX_BUSY 0x01770000U
#define EMAC_DBG_RX_LEVEL 0x00000300U

/* Bus mode: software reset; aligned fixed bursts of 16 in both directions, 32-byte descriptors. */
#define EMAC_BUS_RESET 0x00000001U
#define EMAC_BUS_AFTER_RESET 0x00020100U
#define EMAC_BUS_VALUE 0x02A11080U

/* DMA status: state of the two processes; flags that a write of 1 clears. */
#define EMAC_STS_TX_PROCESS 0x00700000U
#define EMAC_STS_RX_PROCESS 0x000E0000U
#define EMAC_STS_CLEAR_ALL 0x0001E7FFU
#define EMAC_STS_SUMMARY 0x00018000U

/* Operation mode: store and forward in both directions, second frame at once, bad frames are
 * given to the DMA: the FIFO would drop them without a trace. */
#define EMAC_OP_BASE 0x02200084U
#define EMAC_OP_RX 0x00000002U
#define EMAC_OP_TX 0x00002000U
#define EMAC_OP_FLUSH 0x00100000U

/* Interrupt enable: the two group bits and the sources of each group. */
#define EMAC_IEN_NORMAL 0x00010000U
#define EMAC_IEN_ABNORMAL 0x00008000U
#define EMAC_SOURCES_NORMAL (EMAC_FLAG_TX | EMAC_FLAG_TX_EMPTY | EMAC_FLAG_RX)

/* Descriptors */
#define EMAC_OWN 0x80000000U
#define EMAC_TD0_FRAME 0x70000000U /* interrupt at the end, last and first part */
#define EMAC_TD0_RING_END 0x00200000U
#define EMAC_TD0_TIME 0x00020000U
#define EMAC_RD1_RING_END 0x00008000U
#define EMAC_RD0_WHOLE 0x00000300U /* first and last part */
#define EMAC_RD0_TIME 0x00000080U
#define EMAC_RD0_LENGTH_POS 16U
#define EMAC_RD0_LENGTH_MASK 0x3FFFU
#define EMAC_RX_LENGTH_MIN 64U /* with CRC */
#define EMAC_RX_LENGTH_MAX 1522U

/* 1588 clock: on, fine correction, 1 ns units, all received frames */
#define EMAC_TS_BASE 0x00000303U
#define EMAC_TS_LOAD 0x00000004U
#define EMAC_TS_ADD 0x00000008U
#define EMAC_TS_RATE 0x00000020U
#define EMAC_TS_PENDING (EMAC_TS_LOAD | EMAC_TS_ADD | EMAC_TS_RATE)
#define EMAC_TS_SUBTRACT 0x80000000U
#define EMAC_NS_PER_S 1000000000U

#define EMAC_PPS_BASE 0x00000070U /* flexible output, target time starts the pulses */
#define EMAC_PPS_COMMAND 0x0000000FU
#define EMAC_PPS_TRAIN 0x00000002U
#define EMAC_PPS_CANCEL 0x00000003U
#define EMAC_PPS_STOP 0x00000005U
#define EMAC_TARGET_BUSY 0x80000000U
#define EMAC_PPS_WIDTH_MIN 100U
#define EMAC_PPS_WIDTH_MAX 999999000U

#define EMAC_SRAM_FIRST 0x20000000U /* SRAM bank 0..2, 512 Kbyte */
#define EMAC_SRAM_END 0x20080000U

#define EMAC_STATIC_ASSERT(name, condition) typedef char EMAC_Assert_##name[(condition) ? 1 : -1]
EMAC_STATIC_ASSERT(Imr, offsetof(EMAC_RegistersTypeDef, MACIMR) == 0x3CU);
EMAC_STATIC_ASSERT(Ts, offsetof(EMAC_RegistersTypeDef, TSCTRL) == 0x700U);
EMAC_STATIC_ASSERT(Pps, offsetof(EMAC_RegistersTypeDef, PPSCTRL) == 0x72CU);
EMAC_STATIC_ASSERT(Width, offsetof(EMAC_RegistersTypeDef, PPSWIDTH) == 0x764U);
EMAC_STATIC_ASSERT(Bus, offsetof(EMAC_RegistersTypeDef, BUSMODE) == 0x1000U);
EMAC_STATIC_ASSERT(Missed, offsetof(EMAC_RegistersTypeDef, MISSED) == 0x1020U);
EMAC_STATIC_ASSERT(Descriptor, sizeof(EMAC_Descriptor) == 32U);

#define EMAC_CLOCK_ON ((CLK->AHBCLK0 & CLK_AHBCLK0_EMAC0CKEN_Msk) != 0U)

static uint32_t EMAC_Address(const volatile void *p)
{
    return (uint32_t)(uintptr_t)p;
}

static uint32_t EMAC_InSram(const void *p, uint32_t length)
{
    uintptr_t a = (uintptr_t)p;

    return ((a >= EMAC_SRAM_FIRST) && (a < EMAC_SRAM_END) && (length <= (EMAC_SRAM_END - a))) ? 1U
                                                                                              : 0U;
}

/* Initialised and the DMA may run. */
static uint32_t EMAC_IsActive(const EMAC_HandleTypeDef *handle)
{
    return ((handle->state >= EMAC_STATE_RUNNING) && (handle->state <= EMAC_STATE_STOP_FLUSH)) ? 1U
                                                                                               : 0U;
}

static uint32_t EMAC_IsValid(const EMAC_HandleTypeDef *handle)
{
    return ((handle->state == EMAC_STATE_STOPPED) || (EMAC_IsActive(handle) != 0U)) ? 1U : 0U;
}

/* A second write to a register of the MAC clock domain within 4 of its clocks (1.6 us at
 * 10 Mbit/s) can be lost: 2 us or more before every write that may be a repeated one. */
static void EMAC_Delay(uint32_t cycles)
{
    uint32_t n;

    for (n = 0U; n < cycles; n++)
    {
        __NOP();
    }
}

/* Divider code of the MDIO clock, at most 2.5 MHz (HW-041). */
static uint32_t EMAC_MdcCode(uint32_t hclkHz)
{
    uint32_t code = 4U; /* 150..200 MHz */

    if (hclkHz < 35000000U)
    {
        code = 2U;
    }
    else if (hclkHz < 60000000U)
    {
        code = 3U;
    }
    else if (hclkHz < 100000000U)
    {
        code = 0U;
    }
    else if (hclkHz < 150000000U)
    {
        code = 1U;
    }
    else
    {
        code = 4U;
    }
    return code << EMAC_MII_CLOCK_POS;
}

/* Gives receive descriptor n to the DMA, ownership last. */
static void EMAC_ArmRx(const EMAC_HandleTypeDef *handle, uint32_t n)
{
    EMAC_Descriptor *d = &handle->rxRing[n];

    d->word[1] = handle->rxBufferSize | ((n == (handle->rxCount - 1U)) ? EMAC_RD1_RING_END : 0U);
    d->word[2] = EMAC_Address(&handle->rxBuffers[n * handle->rxBufferSize]);
    d->word[3] = 0U;
    __DMB(); /* the DMA must see a complete descriptor */
    d->word[0] = EMAC_OWN;
}

/* Both rings to the start, the DMA is stopped. */
static void EMAC_ResetRings(EMAC_HandleTypeDef *handle)
{
    uint32_t n;

    handle->txHead = 0U;
    handle->txTail = 0U;
    handle->txUsed = 0U;
    handle->rxNext = 0U;
    handle->rxHeld = 0U;
    for (n = 0U; n < handle->txCount; n++)
    {
        handle->txRing[n].word[0] = 0U;
    }
    for (n = 0U; n < handle->rxCount; n++)
    {
        EMAC_ArmRx(handle, n);
    }
    __DSB();
    EMAC0_REGS->RXLIST = EMAC_Address(handle->rxRing);
    EMAC0_REGS->TXLIST = EMAC_Address(handle->txRing);
}

static uint32_t EMAC_AddressValid(const uint8_t *address)
{
    uint32_t sum = 0U;
    uint32_t n;

    for (n = 0U; n < 6U; n++)
    {
        sum |= address[n];
    }
    return ((sum != 0U) && ((address[0] & 1U) == 0U)) ? 1U : 0U;
}

/* Count in range, aligned, inside SRAM. */
/* 1 when [a, a + sizeA) and [b, b + sizeB) share no byte; blocks that only touch are apart. */
static uint32_t EMAC_Apart(const void *a, uint32_t sizeA, const void *b, uint32_t sizeB)
{
    uint64_t first = (uint64_t)(uintptr_t)a;
    uint64_t second = (uint64_t)(uintptr_t)b;

    return (((first + sizeA) <= second) || ((second + sizeB) <= first)) ? 1U : 0U;
}

static uint32_t EMAC_BlockValid(const void *p, uint32_t count, uint32_t size)
{
    return ((count >= 2U) && (count <= EMAC_RING_MAX) && ((EMAC_Address(p) & 3U) == 0U) &&
            (EMAC_InSram(p, count * size) != 0U))
               ? 1U
               : 0U;
}

SPL_Status EMAC_Reset(EMAC_HandleTypeDef *handle)
{
    SPL_REQUIRE(EMAC_CLOCK_ON && ((SYS->IPRST0 & SYS_IPRST0_EMAC0RST_Msk) == 0U), SPL_ERR_STATE);
    SPL_REQUIRE(handle != NULL, SPL_ERR_PARAM);
    if ((EMAC0_REGS->VER == 0U) || ((EMAC0_REGS->BUSMODE & EMAC_BUS_RESET) != 0U))
    {
        return SPL_BUSY;
    }
    if (((EMAC0_REGS->MACCR & (EMAC_CR_TX | EMAC_CR_RX)) != 0U) ||
        ((EMAC0_REGS->OPMODE & (EMAC_OP_TX | EMAC_OP_RX)) != 0U))
    {
        return SPL_ERR_STATE;
    }
    handle->state = 0U;
    EMAC0_REGS->BUSMODE = EMAC_BUS_RESET;
    return SPL_OK;
}

SPL_Status EMAC_StructInit(EMAC_InitTypeDef *config)
{
    uint32_t n;

    SPL_REQUIRE(config != NULL, SPL_ERR_PARAM);
    for (n = 0U; n < 6U; n++)
    {
        config->address[n] = 0U;
    }
    config->filter = 0U;
    config->hclkHz = 0U;
    config->txRing = NULL;
    config->txCount = 0U;
    config->rxRing = NULL;
    config->rxCount = 0U;
    config->rxBuffers = NULL;
    config->rxBufferSize = EMAC_RX_BUFFER_MIN;
    return SPL_OK;
}

SPL_Status EMAC_Init(EMAC_HandleTypeDef *handle, const EMAC_InitTypeDef *config)
{
    uint32_t bus;
    uint32_t txSize;
    uint32_t rxSize;
    uint32_t poolSize;

    SPL_REQUIRE(EMAC_CLOCK_ON, SPL_ERR_STATE);
    SPL_REQUIRE((handle != NULL) && (config != NULL), SPL_ERR_PARAM);
    if ((EMAC_AddressValid(config->address) == 0U) ||
        ((config->filter & ~EMAC_FILTER_MASK) != 0U) || (config->hclkHz < EMAC_HCLK_MIN_HZ) ||
        (config->hclkHz > EMAC_HCLK_MAX_HZ) || (config->rxBufferSize < EMAC_RX_BUFFER_MIN) ||
        (config->rxBufferSize > EMAC_RX_BUFFER_MAX) || ((config->rxBufferSize & 3U) != 0U) ||
        (config->txCount < EMAC_TX_RING_MIN) ||
        (EMAC_BlockValid(config->txRing, config->txCount, (uint32_t)sizeof(EMAC_Descriptor)) ==
         0U) ||
        (EMAC_BlockValid(config->rxRing, config->rxCount, (uint32_t)sizeof(EMAC_Descriptor)) ==
         0U) ||
        (EMAC_BlockValid(config->rxBuffers, config->rxCount, config->rxBufferSize) == 0U))
    {
        return SPL_ERR_PARAM;
    }
    /* the sizes are below 2^24 after the checks above: the products do not wrap */
    txSize = config->txCount * (uint32_t)sizeof(EMAC_Descriptor);
    rxSize = config->rxCount * (uint32_t)sizeof(EMAC_Descriptor);
    poolSize = config->rxCount * config->rxBufferSize;
    if ((EMAC_Apart(config->txRing, txSize, config->rxRing, rxSize) == 0U) ||
        (EMAC_Apart(config->txRing, txSize, config->rxBuffers, poolSize) == 0U) ||
        (EMAC_Apart(config->rxRing, rxSize, config->rxBuffers, poolSize) == 0U))
    {
        return SPL_ERR_PARAM; /* the unit would write descriptors into frames or the other ring */
    }
    bus = EMAC0_REGS->BUSMODE;
    if ((bus & EMAC_BUS_RESET) != 0U)
    {
        return SPL_BUSY;
    }
    if (bus != EMAC_BUS_AFTER_RESET)
    {
        return SPL_ERR_STATE;
    }

    handle->state = 0U;                       /* not usable until the end of this call */
    handle->delay = config->hclkHz / 500000U; /* 2 us */
    handle->mdc = EMAC_MdcCode(config->hclkHz);
    handle->hclkHz = config->hclkHz;
    handle->txRing = config->txRing;
    handle->txCount = config->txCount;
    handle->rxRing = config->rxRing;
    handle->rxCount = config->rxCount;
    handle->rxBuffers = config->rxBuffers;
    handle->rxBufferSize = config->rxBufferSize;
    handle->txRefused = 0U;
    handle->timeStep = 0U;
    handle->timeAddend = 0U;
    handle->ppsOn = 0U;
    handle->ppsStart = 0U;

    EMAC_Delay(handle->delay);
    EMAC0_REGS->BUSMODE = EMAC_BUS_VALUE;
    if (EMAC0_REGS->BUSMODE != EMAC_BUS_VALUE)
    {
        return SPL_ERR_HW;
    }
    EMAC0_REGS->DMAIEN = 0U;
    EMAC_ResetRings(handle);
    EMAC0_REGS->MACIMR = EMAC_MAC_IRQ_OFF;
    /* the write of the low word takes the address over */
    EMAC0_REGS->ADDR0H = ((uint32_t)config->address[5] << 8) | config->address[4];
    EMAC0_REGS->ADDR0L = ((uint32_t)config->address[3] << 24) |
                         ((uint32_t)config->address[2] << 16) |
                         ((uint32_t)config->address[1] << 8) | config->address[0];
    EMAC0_REGS->MACFFR = config->filter;
    EMAC0_REGS->MACCR = EMAC_CR_BASE;
    EMAC0_REGS->OPMODE = EMAC_OP_BASE;
    handle->state = EMAC_STATE_STOPPED;
    return SPL_OK;
}

SPL_Status EMAC_SetLink(const EMAC_HandleTypeDef *handle, uint32_t speedMbps, uint32_t fullDuplex)
{
    uint32_t link = EMAC_CR_BASE;

    SPL_REQUIRE(handle != NULL, SPL_ERR_PARAM);
    if (((speedMbps != 10U) && (speedMbps != 100U)) || (fullDuplex > 1U))
    {
        return SPL_ERR_PARAM;
    }
    if (handle->state != EMAC_STATE_STOPPED)
    {
        return SPL_ERR_STATE;
    }
    link |= (speedMbps == 100U) ? EMAC_CR_100M : 0U;
    link |= (fullDuplex != 0U) ? EMAC_CR_DUPLEX : 0U;
    EMAC_Delay(handle->delay);
    EMAC0_REGS->MACCR = link;
    return SPL_OK;
}

SPL_Status EMAC_Start(EMAC_HandleTypeDef *handle)
{
    uint32_t control;

    SPL_REQUIRE(handle != NULL, SPL_ERR_PARAM);
    if (handle->state != EMAC_STATE_STOPPED)
    {
        return SPL_ERR_STATE;
    }
    /* an old underflow flag would keep the transmit process suspended */
    /* write-1-to-clear, with the summary bits as EMAC_ClearFlags (CCL-2 rerun) */
    EMAC0_REGS->DMASTS = EMAC_FLAG_TX_UNDERFLOW | EMAC_FLAG_TX_EMPTY | EMAC_STS_SUMMARY;
    control = (EMAC0_REGS->MACCR & EMAC_CR_LINK) | EMAC_CR_BASE | EMAC_CR_TX;
    EMAC_Delay(handle->delay);
    EMAC0_REGS->MACCR = control;
    EMAC_Delay(handle->delay);
    EMAC0_REGS->OPMODE = EMAC_OP_BASE | EMAC_OP_TX | EMAC_OP_RX;
    EMAC0_REGS->RXPOLL = 0U;
    /* receiver last: no frame enters the FIFO before its DMA runs */
    EMAC_Delay(handle->delay);
    EMAC0_REGS->MACCR = control | EMAC_CR_RX;
    handle->state = EMAC_STATE_RUNNING;
    return SPL_OK;
}

SPL_Status EMAC_Stop(EMAC_HandleTypeDef *handle)
{
    SPL_Status status = SPL_BUSY;
    uint32_t flags;

    SPL_REQUIRE(handle != NULL, SPL_ERR_PARAM);
    if (handle->rxHeld != 0U)
    {
        return SPL_ERR_STATE; /* the ring reset would give the held buffer back to the DMA */
    }
    flags = EMAC0_REGS->DMASTS;
    switch (handle->state)
    {
    case EMAC_STATE_RUNNING:
        EMAC_Delay(handle->delay);
        EMAC0_REGS->OPMODE = EMAC_OP_BASE | EMAC_OP_RX;
        handle->state = EMAC_STATE_STOP_TX;
        break;
    case EMAC_STATE_STOP_TX:
        /* stopped, not only suspended, and nothing left on the way to the wire */
        if (((flags & EMAC_STS_TX_PROCESS) == 0U) && ((EMAC0_REGS->DBG & EMAC_DBG_TX_BUSY) == 0U))
        {
            uint32_t link = EMAC0_REGS->MACCR & EMAC_CR_LINK;

            EMAC_Delay(handle->delay);
            EMAC0_REGS->MACCR = link | EMAC_CR_BASE;
            handle->state = EMAC_STATE_STOP_RX;
        }
        break;
    case EMAC_STATE_STOP_RX:
        if ((EMAC0_REGS->DBG & EMAC_DBG_RX_LEVEL) == 0U)
        {
            EMAC_Delay(handle->delay);
            EMAC0_REGS->OPMODE = EMAC_OP_BASE;
            handle->state = EMAC_STATE_STOP_DMA;
        }
        break;
    case EMAC_STATE_STOP_DMA:
        if ((flags & (EMAC_STS_TX_PROCESS | EMAC_STS_RX_PROCESS)) == 0U)
        {
            EMAC_Delay(handle->delay);
            EMAC0_REGS->OPMODE = EMAC_OP_BASE | EMAC_OP_FLUSH;
            handle->state = EMAC_STATE_STOP_FLUSH;
        }
        break;
    case EMAC_STATE_STOP_FLUSH:
        if ((EMAC0_REGS->OPMODE & EMAC_OP_FLUSH) == 0U)
        {
            EMAC0_REGS->DMASTS = EMAC_STS_CLEAR_ALL; /* write-1-to-clear */
            EMAC_ResetRings(handle);
            handle->state = EMAC_STATE_STOPPED;
            status = SPL_OK;
        }
        break;
    default:
        status = SPL_ERR_STATE;
        break;
    }
    return status;
}

SPL_Status EMAC_Abort(EMAC_HandleTypeDef *handle)
{
    SPL_REQUIRE(handle != NULL, SPL_ERR_PARAM);
    if (EMAC_IsValid(handle) == 0U)
    {
        return SPL_ERR_STATE;
    }
    EMAC0_REGS->DMAIEN = 0U;
    EMAC_Delay(handle->delay);
    EMAC0_REGS->OPMODE = EMAC_OP_BASE;
    EMAC0_REGS->MACCR = EMAC_CR_BASE;
    handle->state = 0U;
    return SPL_OK;
}

static SPL_Status EMAC_MdioStart(const EMAC_HandleTypeDef *handle, uint32_t phy, uint32_t index,
                                 uint32_t command, uint16_t value)
{
    if ((phy > 31U) || (index > 31U))
    {
        return SPL_ERR_PARAM;
    }
    if (EMAC_IsValid(handle) == 0U)
    {
        return SPL_ERR_STATE;
    }
    if ((EMAC0_REGS->MIIADDR & EMAC_MII_BUSY) != 0U)
    {
        return SPL_BUSY;
    }
    EMAC0_REGS->MIIDATA = value; /* before the command */
    EMAC0_REGS->MIIADDR =
        (phy << EMAC_MII_PHY_POS) | (index << EMAC_MII_INDEX_POS) | handle->mdc | command;
    return SPL_OK;
}

SPL_Status EMAC_MdioRead(const EMAC_HandleTypeDef *handle, uint32_t phy, uint32_t index)
{
    SPL_REQUIRE(handle != NULL, SPL_ERR_PARAM);
    return EMAC_MdioStart(handle, phy, index, EMAC_MII_BUSY, 0U);
}

SPL_Status EMAC_MdioWrite(const EMAC_HandleTypeDef *handle, uint32_t phy, uint32_t index,
                          uint16_t value)
{
    SPL_REQUIRE(handle != NULL, SPL_ERR_PARAM);
    return EMAC_MdioStart(handle, phy, index, EMAC_MII_BUSY | EMAC_MII_WRITE, value);
}

SPL_Status EMAC_MdioResult(const EMAC_HandleTypeDef *handle, uint16_t *value)
{
    SPL_REQUIRE((handle != NULL) && (value != NULL), SPL_ERR_PARAM);
    if (EMAC_IsValid(handle) == 0U)
    {
        return SPL_ERR_STATE;
    }
    if ((EMAC0_REGS->MIIADDR & EMAC_MII_BUSY) != 0U)
    {
        return SPL_BUSY;
    }
    *value = (uint16_t)(EMAC0_REGS->MIIDATA & 0xFFFFU);
    return SPL_OK;
}

SPL_Status EMAC_TxSubmit(EMAC_HandleTypeDef *handle, const uint8_t *data, uint32_t length,
                         uint32_t options)
{
    EMAC_Descriptor *d;
    uint32_t last;

    SPL_REQUIRE((handle != NULL) && (data != NULL), SPL_ERR_PARAM);
    if ((length < EMAC_FRAME_MIN) || (length > EMAC_FRAME_MAX) ||
        (EMAC_InSram(data, length) == 0U) || ((options & ~EMAC_TX_TIMESTAMP) != 0U))
    {
        return SPL_ERR_PARAM;
    }
    if ((handle->state != EMAC_STATE_RUNNING) || ((options != 0U) && (handle->timeStep == 0U)))
    {
        return SPL_ERR_STATE;
    }
    if (handle->txUsed >= handle->txCount)
    {
        handle->txRefused++;
        return SPL_WOULD_BLOCK;
    }
    d = &handle->txRing[handle->txHead];
    last = (handle->txHead == (handle->txCount - 1U)) ? 1U : 0U;
    d->word[1] = length;
    d->word[2] = EMAC_Address(data);
    d->word[3] = 0U;
    __DMB(); /* frame and descriptor complete before the ownership */
    d->word[0] = EMAC_OWN | EMAC_TD0_FRAME | options | ((last != 0U) ? EMAC_TD0_RING_END : 0U);
    __DSB(); /* and the ownership before the poll demand */
    EMAC0_REGS->TXPOLL = 0U;
    handle->txHead = (last != 0U) ? 0U : (handle->txHead + 1U);
    handle->txUsed++;
    return SPL_OK;
}

/* Time of a descriptor; all ones is the mark of a corrupt one. */
static uint8_t EMAC_GetStamp(const EMAC_Descriptor *d, uint32_t present, uint32_t *seconds,
                             uint32_t *nanoseconds)
{
    *nanoseconds = d->word[6];
    *seconds = d->word[7];
    return ((present != 0U) && (*nanoseconds < EMAC_NS_PER_S)) ? 1U : 0U;
}

SPL_Status EMAC_TxReclaim(EMAC_HandleTypeDef *handle, EMAC_TxFrameTypeDef *frame)
{
    const EMAC_Descriptor *d;
    uint32_t status;

    SPL_REQUIRE((handle != NULL) && (frame != NULL), SPL_ERR_PARAM);
    if (EMAC_IsActive(handle) == 0U)
    {
        return SPL_ERR_STATE;
    }
    d = &handle->txRing[handle->txTail];
    if (handle->txUsed == 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    status = d->word[0];
    if ((status & EMAC_OWN) != 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    __DMB(); /* the other words are read after the ownership */
    frame->data = (const uint8_t *)(uintptr_t)d->word[2];
    frame->status = status;
    frame->timeValid =
        EMAC_GetStamp(d, status & EMAC_TD0_TIME, &frame->seconds, &frame->nanoseconds);
    handle->txTail = (handle->txTail == (handle->txCount - 1U)) ? 0U : (handle->txTail + 1U);
    handle->txUsed--;
    return ((status & EMAC_TXS_ERROR) != 0U) ? SPL_ERR_HW : SPL_OK;
}

SPL_Status EMAC_RxPoll(EMAC_HandleTypeDef *handle, EMAC_RxFrameTypeDef *frame)
{
    const EMAC_Descriptor *d;
    uint32_t status;
    uint32_t length;

    SPL_REQUIRE((handle != NULL) && (frame != NULL), SPL_ERR_PARAM);
    if ((EMAC_IsActive(handle) == 0U) || (handle->rxHeld != 0U))
    {
        return SPL_ERR_STATE;
    }
    d = &handle->rxRing[handle->rxNext];
    status = d->word[0];
    if ((status & EMAC_OWN) != 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    __DMB(); /* the other words and the frame are read after the ownership */
    handle->rxHeld = 1U;
    length = (status >> EMAC_RD0_LENGTH_POS) & EMAC_RD0_LENGTH_MASK;
    frame->data = &handle->rxBuffers[handle->rxNext * handle->rxBufferSize];
    frame->status = status;
    frame->timeValid =
        EMAC_GetStamp(d, status & EMAC_RD0_TIME, &frame->seconds, &frame->nanoseconds);
    if (((status & (EMAC_RXS_ERROR | EMAC_RXS_TRUNCATED)) != 0U) ||
        ((status & EMAC_RD0_WHOLE) != EMAC_RD0_WHOLE) || (length < EMAC_RX_LENGTH_MIN) ||
        (length > EMAC_RX_LENGTH_MAX))
    {
        frame->length = 0U;
        return SPL_ERR_HW;
    }
    frame->length = length - 4U;
    return SPL_OK;
}

SPL_Status EMAC_RxRelease(EMAC_HandleTypeDef *handle)
{
    SPL_REQUIRE(handle != NULL, SPL_ERR_PARAM);
    if ((EMAC_IsActive(handle) == 0U) || (handle->rxHeld == 0U))
    {
        return SPL_ERR_STATE;
    }
    EMAC_ArmRx(handle, handle->rxNext);
    __DSB(); /* ownership before the poll demand */
    EMAC0_REGS->RXPOLL = 0U;
    handle->rxNext = (handle->rxNext == (handle->rxCount - 1U)) ? 0U : (handle->rxNext + 1U);
    handle->rxHeld = 0U;
    return SPL_OK;
}

SPL_Status EMAC_ReadLostFrames(EMAC_HandleTypeDef *handle, uint32_t *noBuffer, uint32_t *overflow,
                               uint32_t *txRefused)
{
    uint32_t value;

    SPL_REQUIRE((handle != NULL) && (noBuffer != NULL) && (overflow != NULL) && (txRefused != NULL),
                SPL_ERR_PARAM);
    if (EMAC_IsValid(handle) == 0U)
    {
        return SPL_ERR_STATE;
    }
    value = EMAC0_REGS->MISSED;
    *noBuffer = ((value & 0x00010000U) != 0U) ? 0xFFFFU : (value & 0xFFFFU);
    *overflow = ((value & 0x10000000U) != 0U) ? 0x7FFU : ((value >> 17) & 0x7FFU);
    *txRefused = handle->txRefused;
    handle->txRefused = 0U;
    return SPL_OK;
}

SPL_Status EMAC_ReadFlags(uint32_t *flags)
{
    SPL_REQUIRE(EMAC_CLOCK_ON, SPL_ERR_STATE);
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    *flags = EMAC0_REGS->DMASTS & EMAC_FLAGS_ALL;
    return SPL_OK;
}

SPL_Status EMAC_ClearFlags(uint32_t flags)
{
    SPL_REQUIRE(EMAC_CLOCK_ON, SPL_ERR_STATE);
    if ((flags & ~EMAC_FLAGS_ALL) != 0U)
    {
        return SPL_ERR_PARAM; /* reserved bits */
    }
    if (flags != 0U)
    {
        /* write-1-to-clear; the two summary bits stay set as long as they are not cleared too */
        EMAC0_REGS->DMASTS = flags | EMAC_STS_SUMMARY;
    }
    return SPL_OK;
}

SPL_Status EMAC_SetInterrupts(uint32_t sources)
{
    uint32_t enable = sources;

    SPL_REQUIRE(EMAC_CLOCK_ON, SPL_ERR_STATE);
    if ((sources & ~EMAC_FLAGS_ALL) != 0U)
    {
        return SPL_ERR_PARAM;
    }
    if ((sources != 0U) && (EMAC0_REGS->BUSMODE != EMAC_BUS_VALUE))
    {
        return SPL_ERR_STATE; /* no good EMAC_Init since the last reset */
    }
    enable |= ((sources & EMAC_SOURCES_NORMAL) != 0U) ? EMAC_IEN_NORMAL : 0U;
    enable |= ((sources & ~EMAC_SOURCES_NORMAL) != 0U) ? EMAC_IEN_ABNORMAL : 0U;
    EMAC0_REGS->DMAIEN = enable;
    return (EMAC0_REGS->DMAIEN == enable) ? SPL_OK : SPL_ERR_HW;
}

SPL_Status EMAC_SetFilter(const EMAC_HandleTypeDef *handle, uint32_t filter)
{
    SPL_REQUIRE(handle != NULL, SPL_ERR_PARAM);
    if ((filter & ~EMAC_FILTER_MASK) != 0U)
    {
        return SPL_ERR_PARAM;
    }
    if (EMAC_IsValid(handle) == 0U)
    {
        return SPL_ERR_STATE;
    }
    EMAC_Delay(handle->delay);
    EMAC0_REGS->MACFFR = filter;
    return SPL_OK;
}

/* Starts one take-over of the 1588 clock; the caller has seen that none is pending. */
static void EMAC_TimeCommand(const EMAC_HandleTypeDef *handle, uint32_t command)
{
    EMAC_Delay(handle->delay);
    EMAC0_REGS->TSCTRL = EMAC_TS_BASE | command;
}

static SPL_Status EMAC_TimeReady(const EMAC_HandleTypeDef *handle)
{
    SPL_Status status = SPL_OK;

    if ((EMAC_IsValid(handle) == 0U) || (handle->timeStep == 0U))
    {
        status = SPL_ERR_STATE;
    }
    else if ((EMAC0_REGS->TSCTRL & EMAC_TS_PENDING) != 0U)
    {
        status = SPL_BUSY;
    }
    else
    {
        status = SPL_OK;
    }
    return status;
}

SPL_Status EMAC_TimeEnable(EMAC_HandleTypeDef *handle)
{
    uint32_t step;
    uint32_t steps;

    SPL_REQUIRE(handle != NULL, SPL_ERR_PARAM);
    if ((handle->state != EMAC_STATE_STOPPED) || (handle->timeStep != 0U))
    {
        return SPL_ERR_STATE;
    }
    /* Step of two HCLK periods or more: room for the rate correction. A divisor of one second:
     * the second and the PPS period are exact (25 MHz: 80, 200 MHz: 10). */
    step = (2U * (EMAC_NS_PER_S / 1000U)) / (handle->hclkHz / 1000U);
    while (((EMAC_NS_PER_S % step) != 0U) || ((step * (handle->hclkHz / 1000U)) < 2000000U))
    {
        step++;
    }
    steps = EMAC_NS_PER_S / step; /* per second */
    handle->timeAddend =
        (uint32_t)((((uint64_t)steps << 32) + (handle->hclkHz / 2U)) / handle->hclkHz);
    handle->timeStep = step;
    EMAC0_REGS->TSCTRL = EMAC_TS_BASE;
    EMAC0_REGS->SSINC = step;
    EMAC0_REGS->ADDEND = handle->timeAddend;
    EMAC_TimeCommand(handle, EMAC_TS_RATE);
    return SPL_OK;
}

SPL_Status EMAC_TimeSet(const EMAC_HandleTypeDef *handle, uint32_t seconds, uint32_t nanoseconds)
{
    SPL_Status status;

    SPL_REQUIRE(handle != NULL, SPL_ERR_PARAM);
    if (nanoseconds >= EMAC_NS_PER_S)
    {
        return SPL_ERR_PARAM;
    }
    if (handle->ppsOn != 0U)
    {
        return SPL_ERR_STATE;
    }
    status = EMAC_TimeReady(handle);
    if (status == SPL_OK)
    {
        EMAC0_REGS->TIMESU = seconds;
        EMAC0_REGS->TIMENU = nanoseconds;
        EMAC_TimeCommand(handle, EMAC_TS_LOAD);
    }
    return status;
}

SPL_Status EMAC_TimeShift(const EMAC_HandleTypeDef *handle, int32_t nanoseconds)
{
    SPL_Status status;
    uint32_t amount = (nanoseconds < 0) ? (0U - (uint32_t)nanoseconds) : (uint32_t)nanoseconds;

    SPL_REQUIRE(handle != NULL, SPL_ERR_PARAM);
    if (amount >= EMAC_NS_PER_S)
    {
        return SPL_ERR_PARAM;
    }
    if (handle->ppsOn != 0U)
    {
        return SPL_ERR_STATE;
    }
    status = EMAC_TimeReady(handle);
    if (status == SPL_OK)
    {
        EMAC0_REGS->TIMESU = 0U;
        EMAC0_REGS->TIMENU = amount | ((nanoseconds < 0) ? EMAC_TS_SUBTRACT : 0U);
        EMAC_TimeCommand(handle, EMAC_TS_ADD);
    }
    return status;
}

SPL_Status EMAC_TimeSetRate(const EMAC_HandleTypeDef *handle, int32_t partsPerBillion)
{
    SPL_Status status;
    int64_t change;

    SPL_REQUIRE(handle != NULL, SPL_ERR_PARAM);
    if ((partsPerBillion > EMAC_RATE_MAX_PPB) || (partsPerBillion < -EMAC_RATE_MAX_PPB))
    {
        return SPL_ERR_PARAM;
    }
    status = EMAC_TimeReady(handle);
    if (status == SPL_OK)
    {
        change = ((int64_t)handle->timeAddend * partsPerBillion) / (int64_t)EMAC_NS_PER_S;
        EMAC0_REGS->ADDEND = (uint32_t)((int64_t)handle->timeAddend + change);
        EMAC_TimeCommand(handle, EMAC_TS_RATE);
    }
    return status;
}

SPL_Status EMAC_TimeGet(const EMAC_HandleTypeDef *handle, uint32_t *seconds, uint32_t *nanoseconds)
{
    uint32_t first;

    SPL_REQUIRE((handle != NULL) && (seconds != NULL) && (nanoseconds != NULL), SPL_ERR_PARAM);
    if ((EMAC_IsValid(handle) == 0U) || (handle->timeStep == 0U))
    {
        return SPL_ERR_STATE;
    }
    first = EMAC0_REGS->TIMES;
    *nanoseconds = EMAC0_REGS->TIMEN;
    *seconds = EMAC0_REGS->TIMES;
    if (*seconds != first)
    {
        *nanoseconds = EMAC0_REGS->TIMEN; /* a second began in between: read behind it */
    }
    return SPL_OK;
}

static uint32_t EMAC_PpsPending(void)
{
    return (((EMAC0_REGS->PPSCTRL & EMAC_PPS_COMMAND) != 0U) ||
            ((EMAC0_REGS->TARGETN & EMAC_TARGET_BUSY) != 0U))
               ? 1U
               : 0U;
}

/* Whole seconds from now to the start of `second`, from a consistent pair seconds + nanoseconds:
 * ahead - 1 when the present second has begun (nanoseconds not 0). *ahead is the raw difference of
 * the seconds, used for "in the past" (above 0x7FFFFFFF). */
static uint32_t EMAC_Margin(uint32_t second, uint32_t *ahead)
{
    uint32_t first = EMAC0_REGS->TIMES;
    uint32_t nanoseconds = EMAC0_REGS->TIMEN;
    uint32_t now = EMAC0_REGS->TIMES;

    if (now != first)
    {
        nanoseconds = EMAC0_REGS->TIMEN; /* a second began in between: read behind it */
    }
    *ahead = second - now;
    return ((*ahead != 0U) && (*ahead <= 0x7FFFFFFFU) && (nanoseconds != 0U)) ? (*ahead - 1U)
                                                                              : *ahead;
}

SPL_Status EMAC_PpsStart(EMAC_HandleTypeDef *handle, uint32_t startSecond, uint32_t widthNs)
{
    uint32_t ahead;

    SPL_REQUIRE(handle != NULL, SPL_ERR_PARAM);
    if ((widthNs < EMAC_PPS_WIDTH_MIN) || (widthNs > EMAC_PPS_WIDTH_MAX))
    {
        return SPL_ERR_PARAM;
    }
    if ((EMAC_IsValid(handle) == 0U) || (handle->timeStep == 0U) || (handle->ppsOn != 0U))
    {
        return SPL_ERR_STATE;
    }
    if ((EMAC_Margin(startSecond, &ahead) < 2U) || (ahead > 0x7FFFFFFFU))
    {
        return SPL_ERR_STATE; /* less than 2.000000000 s ahead, or in the past */
    }
    if (EMAC_PpsPending() != 0U)
    {
        return SPL_BUSY;
    }
    EMAC0_REGS->PPSINT = (EMAC_NS_PER_S / handle->timeStep) - 1U;
    EMAC0_REGS->PPSWIDTH = (widthNs / handle->timeStep) - 1U;
    EMAC0_REGS->TARGETS = startSecond;
    EMAC0_REGS->TARGETN = 0U;
    EMAC_Delay(handle->delay);
    EMAC0_REGS->PPSCTRL = EMAC_PPS_BASE | EMAC_PPS_TRAIN;
    handle->ppsStart = startSecond;
    handle->ppsOn = 1U;
    return SPL_OK;
}

SPL_Status EMAC_PpsStop(EMAC_HandleTypeDef *handle)
{
    uint32_t command = EMAC_PPS_STOP;
    uint32_t ahead;
    uint32_t margin;

    SPL_REQUIRE(handle != NULL, SPL_ERR_PARAM);
    if ((EMAC_IsValid(handle) == 0U) || (handle->ppsOn == 0U))
    {
        return SPL_ERR_STATE;
    }
    if (EMAC_PpsPending() != 0U)
    {
        return SPL_BUSY;
    }
    margin = EMAC_Margin(handle->ppsStart, &ahead);
    if ((ahead != 0U) && (ahead <= 0x7FFFFFFFU))
    {
        if (margin < 2U)
        {
            return SPL_BUSY; /* the first pulse is less than 2 s away */
        }
        command = EMAC_PPS_CANCEL;
    }
    EMAC_Delay(handle->delay);
    EMAC0_REGS->PPSCTRL = EMAC_PPS_BASE | command;
    handle->ppsOn = 0U;
    return SPL_OK;
}
