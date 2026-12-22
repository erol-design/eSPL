/* HSUSBD driver, see Inc/m460_hsusbd.h and Docs/v0.1_HSUSBD_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_hsusbd.h"
#include "m460_priv.h"

#define HSUSBD_SOURCE_LAST (HSUSBD_SLOTS + 1U)

/* Control register. Bits 0 and 1 (NAK of the status stage, stall) change only when the two lowest
 * bits of the value written are 00 or 10; 01 leaves both as they are. */
#define HSUSBD_CEP_RELEASE 0x0U
#define HSUSBD_CEP_STALL 0x2U
#define HSUSBD_CEP_ZERO 0x5U
#define HSUSBD_CEP_FLUSH 0x9U
#define HSUSBD_CEP_ZERO_WAITS 0x4U

#define HSUSBD_COUNT_MASK 0xFFFFU
#define HSUSBD_CTL_CLEAR_ALL 0x1FFFU
#define HSUSBD_CTL_NEW_SETUP 0x042EU /* setup, OUT and IN token, sent, status done */
#define HSUSBD_EPT_CLEAR_ALL 0x1FFCU /* bits 1..0 are read only */
#define HSUSBD_EPT_ARRIVED 0x1010U   /* received, short packet received */
#define HSUSBD_BUS_CLEAR_ALL 0x17FU

/* Endpoint response register. Bit 3 reads the data toggle and a written 1 clears it: it is never
 * copied back. */
#define HSUSBD_RSP_FLUSH 0x01U
#define HSUSBD_RSP_DATA0 0x08U
#define HSUSBD_RSP_HALT 0x10U
#define HSUSBD_RSP_ZERO 0x20U
#define HSUSBD_RSP_SHORT 0x40U
#define HSUSBD_RSP_WAITS (HSUSBD_RSP_ZERO | HSUSBD_RSP_SHORT)

#define HSUSBD_CFG_OPEN 0x01U
#define HSUSBD_CFG_IN 0x08U
#define HSUSBD_CFG_ADDRESS 0xF8U /* number and direction */
#define HSUSBD_DMA_RESET 0x80U

#define HSUSBD_CLOCK_ON ((CLK->AHBCLK0 & CLK_AHBCLK0_HSUSBDCKEN_Msk) != 0U)

/* Endpoint 0 has its buffer: only a good HSUSBD_Init gives it, a failed one takes it away. */
#define HSUSBD_IS_READY (HSUSBD->CEPBUFEND == (HSUSBD_CONTROL_PACKET - 1U))
/* With the pull-up off the controller keeps the packet memory and the halt bits in reset. */
#define HSUSBD_CONNECTED ((HSUSBD->PHYCTL & HSUSBD_PHYCTL_DPPUEN_Msk) != 0U)

#define HSUSBD_PHY_FIELDS                                                                          \
    (SYS_USBPHY_HSUSBROLE_Msk | SYS_USBPHY_HSUSBEN_Msk | SYS_USBPHY_HSUSBACT_Msk)
#define HSUSBD_PHY_ON (SYS_USBPHY_HSUSBEN_Msk | SYS_USBPHY_HSUSBACT_Msk)

SPL_Status HSUSBD_PhyPowerOn(void)
{
    uint32_t phy = (uint32_t)SYS->USBPHY;

    if ((M460_RegistersUnlocked() == 0U) || ((phy & HSUSBD_PHY_ON) != 0U))
    {
        return SPL_ERR_STATE;
    }
    SYS->USBPHY = (phy & ~(uint32_t)HSUSBD_PHY_FIELDS) | (uint32_t)SYS_USBPHY_HSUSBEN_Msk;
    return ((SYS->USBPHY & HSUSBD_PHY_FIELDS) == SYS_USBPHY_HSUSBEN_Msk) ? SPL_OK : SPL_ERR_HW;
}

SPL_Status HSUSBD_PhyActivate(void)
{
    uint32_t phy = (uint32_t)SYS->USBPHY;

    if ((M460_RegistersUnlocked() == 0U) || ((phy & HSUSBD_PHY_FIELDS) != SYS_USBPHY_HSUSBEN_Msk))
    {
        return SPL_ERR_STATE;
    }
    SYS->USBPHY = phy | (uint32_t)SYS_USBPHY_HSUSBACT_Msk;
    return ((SYS->USBPHY & HSUSBD_PHY_FIELDS) == HSUSBD_PHY_ON) ? SPL_OK : SPL_ERR_HW;
}

static void HSUSBD_CloseSlot(uint32_t slot)
{
    HSUSBD_EP_T *ep = &HSUSBD->EP[slot];

    HSUSBD->GINTEN &= ~(4U << slot);
    ep->EPINTEN = 0U;
    ep->EPCFG = 0U;
    ep->EPRSPCTL = HSUSBD_RSP_FLUSH;
    ep->EPINTSTS = HSUSBD_EPT_CLEAR_ALL; /* write-1-to-clear */
}

/* Empties endpoint 0 (bytes and a waiting zero-length packet) without a change of NAK and stall.
 * Only when there is something: a flush on an empty buffer can meet a packet on its way in. */
static void HSUSBD_EmptyControl(void)
{
    if (((HSUSBD->CEPDATCNT & HSUSBD_COUNT_MASK) != 0U) ||
        ((HSUSBD->CEPCTL & HSUSBD_CEP_ZERO_WAITS) != 0U))
    {
        HSUSBD->CEPCTL = HSUSBD_CEP_FLUSH;
    }
}

/* Address 0, no endpoint, endpoint 0 empty, its old flags cleared. */
static void HSUSBD_DefaultState(void)
{
    uint32_t slot;

    HSUSBD->FADDR = 0U;
    for (slot = 0U; slot < HSUSBD_SLOTS; slot++)
    {
        HSUSBD_CloseSlot(slot);
    }
    HSUSBD_EmptyControl();
    HSUSBD->CEPINTSTS = HSUSBD_CTL_CLEAR_ALL; /* write-1-to-clear */
}

SPL_Status HSUSBD_Init(uint32_t speed)
{
    uint32_t oper = (speed == HSUSBD_SPEED_HIGH) ? (uint32_t)HSUSBD_OPER_HISPDEN_Msk : 0U;
    uint32_t phy;

    if (speed > HSUSBD_SPEED_HIGH)
    {
        return SPL_ERR_PARAM;
    }
    /* without its supply the controller never answers: no access before this check */
    if ((SYS->USBPHY & HSUSBD_PHY_FIELDS) != HSUSBD_PHY_ON)
    {
        return SPL_ERR_STATE;
    }
    SPL_REQUIRE(HSUSBD_CLOCK_ON, SPL_ERR_STATE);
    phy = (uint32_t)HSUSBD->PHYCTL;
    if ((phy & HSUSBD_PHYCTL_DPPUEN_Msk) != 0U)
    {
        return SPL_ERR_STATE;
    }
    if ((phy & HSUSBD_PHYCTL_PHYEN_Msk) == 0U)
    {
        HSUSBD->PHYCTL = (uint32_t)HSUSBD_PHYCTL_PHYEN_Msk;
        return SPL_BUSY;
    }
    if ((phy & HSUSBD_PHYCTL_PHYCLKSTB_Msk) == 0U)
    {
        return SPL_BUSY;
    }

    HSUSBD->GINTEN = 0U;
    HSUSBD->BUSINTEN = 0U;
    HSUSBD->CEPINTEN = 0U;
    HSUSBD->OPER = oper;
    HSUSBD->CEPBUFST = 0U;
    HSUSBD->CEPBUFEND = HSUSBD_CONTROL_PACKET - 1U;
    if (((HSUSBD->OPER & HSUSBD_OPER_HISPDEN_Msk) != oper) || !HSUSBD_IS_READY)
    {
        HSUSBD->CEPBUFEND = 0U; /* HSUSBD_IS_READY: 0 */
        return SPL_ERR_HW;
    }
    HSUSBD->DMACNT = 0U;
    HSUSBD->DMACTL = HSUSBD_DMA_RESET;
    HSUSBD->DMACTL = 0U;
    HSUSBD_DefaultState();
    HSUSBD->BUSINTSTS = HSUSBD_BUS_CLEAR_ALL; /* write-1-to-clear */
    return SPL_OK;
}

SPL_Status HSUSBD_Connect(void)
{
    SPL_REQUIRE(HSUSBD_CLOCK_ON, SPL_ERR_STATE);
    if (((HSUSBD->PHYCTL & HSUSBD_PHYCTL_PHYCLKSTB_Msk) == 0U) || !HSUSBD_IS_READY)
    {
        return SPL_ERR_STATE;
    }
    HSUSBD->PHYCTL |= (uint32_t)HSUSBD_PHYCTL_DPPUEN_Msk;
    return SPL_OK;
}

SPL_Status HSUSBD_ReadStatus(uint32_t *status)
{
    uint32_t phy;
    uint32_t value;

    SPL_REQUIRE(HSUSBD_CLOCK_ON, SPL_ERR_STATE);
    SPL_REQUIRE(status != NULL, SPL_ERR_PARAM);
    phy = (uint32_t)HSUSBD->PHYCTL;
    value = ((HSUSBD->OPER & HSUSBD_OPER_CURSPD_Msk) != 0U) ? HSUSBD_STATUS_HIGH_SPEED : 0U;
    value |= ((phy & HSUSBD_PHYCTL_DPPUEN_Msk) != 0U) ? HSUSBD_STATUS_CONNECTED : 0U;
    value |= ((phy & HSUSBD_PHYCTL_VBUSDET_Msk) != 0U) ? HSUSBD_STATUS_VBUS : 0U;
    *status = value;
    return SPL_OK;
}

SPL_Status HSUSBD_BusReset(void)
{
    SPL_REQUIRE(HSUSBD_CLOCK_ON, SPL_ERR_STATE);
    if (!HSUSBD_IS_READY)
    {
        return SPL_ERR_STATE;
    }
    HSUSBD_DefaultState();
    return SPL_OK;
}

SPL_Status HSUSBD_SetAddress(uint32_t address)
{
    SPL_REQUIRE(HSUSBD_CLOCK_ON, SPL_ERR_STATE);
    if (address > 127U)
    {
        return SPL_ERR_PARAM;
    }
    if (!HSUSBD_IS_READY)
    {
        return SPL_ERR_STATE;
    }
    HSUSBD->FADDR = address;
    return SPL_OK;
}

SPL_Status HSUSBD_ReadSources(uint32_t *sources)
{
    SPL_REQUIRE(HSUSBD_CLOCK_ON, SPL_ERR_STATE);
    SPL_REQUIRE(sources != NULL, SPL_ERR_PARAM);
    *sources = HSUSBD->GINTSTS & HSUSBD->GINTEN;
    return SPL_OK;
}

/* Flags a source offers. */
static uint32_t HSUSBD_FlagsOf(uint32_t source)
{
    uint32_t flags;

    if (source == HSUSBD_SOURCE_BUS)
    {
        flags = HSUSBD_BUS_ALL;
    }
    else if (source == HSUSBD_SOURCE_CONTROL)
    {
        flags = HSUSBD_CTL_ALL;
    }
    else
    {
        flags = HSUSBD_EPT_ALL;
    }
    return flags;
}

SPL_Status HSUSBD_ReadFlags(uint32_t source, uint32_t *flags)
{
    uint32_t value;

    SPL_REQUIRE(HSUSBD_CLOCK_ON, SPL_ERR_STATE);
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    if (source > HSUSBD_SOURCE_LAST)
    {
        return SPL_ERR_PARAM;
    }
    if (source == HSUSBD_SOURCE_BUS)
    {
        value = HSUSBD->BUSINTSTS;
    }
    else if (source == HSUSBD_SOURCE_CONTROL)
    {
        value = HSUSBD->CEPINTSTS;
    }
    else
    {
        value = HSUSBD->EP[source - 2U].EPINTSTS;
    }
    *flags = value & HSUSBD_FlagsOf(source);
    return SPL_OK;
}

SPL_Status HSUSBD_ClearFlags(uint32_t source, uint32_t flags)
{
    SPL_REQUIRE(HSUSBD_CLOCK_ON, SPL_ERR_STATE);
    if ((source > HSUSBD_SOURCE_LAST) || ((flags & ~HSUSBD_FlagsOf(source)) != 0U) ||
        ((source == HSUSBD_SOURCE_CONTROL) && ((flags & HSUSBD_CTL_SETUP) != 0U)))
    {
        return SPL_ERR_PARAM; /* not a flag to clear here */
    }
    if (source == HSUSBD_SOURCE_BUS)
    {
        HSUSBD->BUSINTSTS = flags; /* write-1-to-clear */
    }
    else if (source == HSUSBD_SOURCE_CONTROL)
    {
        HSUSBD->CEPINTSTS = flags; /* write-1-to-clear */
    }
    else
    {
        HSUSBD->EP[source - 2U].EPINTSTS = flags; /* write-1-to-clear */
    }
    return SPL_OK;
}

/* Own and global enable of one source off. */
static void HSUSBD_SourceOff(uint32_t source)
{
    if (source == HSUSBD_SOURCE_BUS)
    {
        HSUSBD->BUSINTEN = 0U;
    }
    else if (source == HSUSBD_SOURCE_CONTROL)
    {
        HSUSBD->CEPINTEN = 0U;
    }
    else
    {
        HSUSBD->EP[source - 2U].EPINTEN = 0U;
    }
    HSUSBD->GINTEN &= ~(1U << source);
}

SPL_Status HSUSBD_SetInterrupts(uint32_t source, uint32_t flags)
{
    uint32_t value;

    SPL_REQUIRE(HSUSBD_CLOCK_ON, SPL_ERR_STATE);
    if ((source > HSUSBD_SOURCE_LAST) || ((flags & ~HSUSBD_FlagsOf(source)) != 0U))
    {
        return SPL_ERR_PARAM;
    }
    if ((flags != 0U) && !HSUSBD_IS_READY)
    {
        return SPL_ERR_STATE;
    }
    if (source == HSUSBD_SOURCE_BUS)
    {
        HSUSBD->BUSINTEN = flags;
        value = HSUSBD->BUSINTEN;
    }
    else if (source == HSUSBD_SOURCE_CONTROL)
    {
        HSUSBD->CEPINTEN = flags;
        value = HSUSBD->CEPINTEN;
    }
    else
    {
        HSUSBD->EP[source - 2U].EPINTEN = flags;
        value = HSUSBD->EP[source - 2U].EPINTEN;
    }
    if (flags != 0U)
    {
        HSUSBD->GINTEN |= 1U << source;
    }
    else
    {
        HSUSBD->GINTEN &= ~(1U << source);
    }
    if ((value != flags) || (((HSUSBD->GINTEN >> source) & 1U) != ((flags != 0U) ? 1U : 0U)))
    {
        HSUSBD_SourceOff(source); /* a defined state: this source gives no interrupt */
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

/* Packet memory: words for speed, the rest by bytes; the controller counts the bytes of each
 * access. The position is word aligned because every packet starts in an empty buffer. */
static void HSUSBD_PushBytes(volatile uint32_t *word, volatile uint8_t *byte, const uint8_t *data,
                             uint32_t length)
{
    uint32_t n = 0U;

    while ((length - n) >= 4U)
    {
        *word = (uint32_t)data[n] | ((uint32_t)data[n + 1U] << 8) | ((uint32_t)data[n + 2U] << 16) |
                ((uint32_t)data[n + 3U] << 24);
        n += 4U;
    }
    while (n < length)
    {
        *byte = data[n];
        n++;
    }
}

static void HSUSBD_PopBytes(const volatile uint32_t *word, const volatile uint8_t *byte,
                            uint8_t *buffer, uint32_t length)
{
    uint32_t n = 0U;

    while ((length - n) >= 4U)
    {
        uint32_t value = *word;

        buffer[n] = (uint8_t)value;
        buffer[n + 1U] = (uint8_t)(value >> 8);
        buffer[n + 2U] = (uint8_t)(value >> 16);
        buffer[n + 3U] = (uint8_t)(value >> 24);
        n += 4U;
    }
    while (n < length)
    {
        buffer[n] = *byte;
        n++;
    }
}

static uint32_t HSUSBD_SetupWaits(void)
{
    return (uint32_t)(HSUSBD->CEPINTSTS & HSUSBD_CTL_SETUP);
}

static void HSUSBD_SetupWords(uint32_t words[2])
{
    words[0] = (HSUSBD->SETUP1_0 & 0xFFFFU) | ((HSUSBD->SETUP3_2 & 0xFFFFU) << 16);
    words[1] = (HSUSBD->SETUP5_4 & 0xFFFFU) | ((HSUSBD->SETUP7_6 & 0xFFFFU) << 16);
}

SPL_Status HSUSBD_ReadSetup(uint8_t setup[8])
{
    uint32_t words[2];
    uint32_t again[2];
    uint32_t n;

    SPL_REQUIRE(HSUSBD_CLOCK_ON, SPL_ERR_STATE);
    SPL_REQUIRE(setup != NULL, SPL_ERR_PARAM);
    if (!HSUSBD_IS_READY)
    {
        return SPL_ERR_STATE;
    }
    if (HSUSBD_SetupWaits() == 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    /* cleared first: the next setup packet sets it again; the received flag is left alone, the data
     * may be here already */
    HSUSBD->CEPINTSTS = HSUSBD_CTL_NEW_SETUP; /* write-1-to-clear */
    HSUSBD_SetupWords(words);
    for (n = 0U; n < 4U; n++)
    {
        setup[n] = (uint8_t)(words[0] >> (8U * n));
        setup[n + 4U] = (uint8_t)(words[1] >> (8U * n));
    }
    HSUSBD_SetupWords(again);
    if ((HSUSBD_SetupWaits() != 0U) || (words[0] != again[0]) || (words[1] != again[1]))
    {
        return SPL_WOULD_BLOCK; /* parts of two packets, or a packet that is replaced already */
    }
    /* without an OUT data stage everything in the buffer is left over from an earlier request */
    if (((words[0] & 0x80U) != 0U) || ((words[1] >> 16) == 0U))
    {
        HSUSBD_EmptyControl();
    }
    return SPL_OK;
}

SPL_Status HSUSBD_ControlWrite(const uint8_t *data, uint32_t length)
{
    SPL_REQUIRE(HSUSBD_CLOCK_ON, SPL_ERR_STATE);
    SPL_REQUIRE((data != NULL) || (length == 0U), SPL_ERR_PARAM);
    if (length > HSUSBD_CONTROL_PACKET)
    {
        return SPL_ERR_PARAM;
    }
    if (!HSUSBD_IS_READY || (HSUSBD_SetupWaits() != 0U))
    {
        return SPL_ERR_STATE;
    }
    if (((HSUSBD->CEPINTSTS & HSUSBD_CTL_IN_TOKEN) == 0U) ||
        ((HSUSBD->CEPDATCNT & HSUSBD_COUNT_MASK) != 0U) ||
        ((HSUSBD->CEPCTL & HSUSBD_CEP_ZERO_WAITS) != 0U))
    {
        return SPL_WOULD_BLOCK;
    }
    HSUSBD->CEPINTSTS = HSUSBD_CTL_IN_TOKEN | HSUSBD_CTL_SENT; /* write-1-to-clear */
    if (length == 0U)
    {
        HSUSBD->CEPCTL = HSUSBD_CEP_ZERO;
    }
    else
    {
        HSUSBD_PushBytes(&HSUSBD->CEPDAT, &HSUSBD->CEPDAT_BYTE, data, length);
        HSUSBD->CEPTXCNT = length;
    }
    return SPL_OK;
}

SPL_Status HSUSBD_ControlRead(uint8_t *buffer, uint32_t size, uint32_t *length)
{
    uint32_t flagged;
    uint32_t count;

    SPL_REQUIRE(HSUSBD_CLOCK_ON, SPL_ERR_STATE);
    SPL_REQUIRE((buffer != NULL) && (length != NULL), SPL_ERR_PARAM);
    if (size < HSUSBD_CONTROL_PACKET)
    {
        return SPL_ERR_PARAM;
    }
    if (!HSUSBD_IS_READY || (HSUSBD_SetupWaits() != 0U))
    {
        return SPL_ERR_STATE;
    }
    /* a packet that arrived while the setup flag was still set has no flag of its own */
    flagged = (uint32_t)(HSUSBD->CEPINTSTS & HSUSBD_CTL_RECEIVED);
    count = (uint32_t)(HSUSBD->CEPDATCNT & HSUSBD_COUNT_MASK);
    if ((flagged == 0U) && (count == 0U))
    {
        return SPL_WOULD_BLOCK;
    }
    /* before the read: an empty buffer takes the next packet at once, with its own flag */
    HSUSBD->CEPINTSTS = HSUSBD_CTL_RECEIVED; /* write-1-to-clear */
    if (count > HSUSBD_CONTROL_PACKET)
    {
        HSUSBD->CEPCTL = HSUSBD_CEP_FLUSH;
        return SPL_ERR_HW;
    }
    HSUSBD_PopBytes(&HSUSBD->CEPDAT, &HSUSBD->CEPDAT_BYTE, buffer, count);
    *length = count;
    return SPL_OK;
}

SPL_Status HSUSBD_ControlStatus(void)
{
    SPL_REQUIRE(HSUSBD_CLOCK_ON, SPL_ERR_STATE);
    if (!HSUSBD_IS_READY || (HSUSBD_SetupWaits() != 0U))
    {
        return SPL_ERR_STATE;
    }
    if ((HSUSBD->CEPCTL & HSUSBD_CEP_ZERO_WAITS) != 0U)
    {
        return SPL_WOULD_BLOCK; /* the write below would take the zero-length packet back */
    }
    HSUSBD->CEPINTSTS = HSUSBD_CTL_STATUS_DONE; /* write-1-to-clear */
    HSUSBD->CEPCTL = HSUSBD_CEP_RELEASE;
    return SPL_OK;
}

SPL_Status HSUSBD_ControlStall(void)
{
    SPL_REQUIRE(HSUSBD_CLOCK_ON, SPL_ERR_STATE);
    if (!HSUSBD_IS_READY || (HSUSBD_SetupWaits() != 0U))
    {
        return SPL_ERR_STATE;
    }
    HSUSBD->CEPINTSTS = HSUSBD_CTL_RECEIVED; /* write-1-to-clear */
    /* always flushed: the host asks for room with PING also after the stall */
    HSUSBD->CEPCTL = HSUSBD_CEP_FLUSH;
    HSUSBD->CEPCTL = HSUSBD_CEP_STALL;
    return SPL_OK;
}

static uint32_t HSUSBD_PacketSizeValid(uint32_t type, uint32_t size)
{
    uint32_t valid;

    if (type == HSUSBD_TYPE_BULK)
    {
        valid = ((size == 8U) || (size == 16U) || (size == 32U) || (size == 64U) || (size == 512U))
                    ? 1U
                    : 0U;
    }
    else if (type == HSUSBD_TYPE_INTERRUPT)
    {
        valid = ((size >= 4U) && (size <= 1024U)) ? 1U : 0U;
    }
    else
    {
        valid = 0U;
    }
    return valid;
}

SPL_Status HSUSBD_EndpointOpen(const HSUSBD_EndpointTypeDef *endpoint)
{
    HSUSBD_EP_T *ep;
    uint32_t number;
    uint32_t config;
    uint32_t last;
    uint32_t slot;
    SPL_Status status = SPL_OK;

    SPL_REQUIRE(HSUSBD_CLOCK_ON, SPL_ERR_STATE);
    SPL_REQUIRE(endpoint != NULL, SPL_ERR_PARAM);
    number = endpoint->address & 0x0FU;
    if ((endpoint->slot >= HSUSBD_SLOTS) || (number == 0U) ||
        ((endpoint->address & ~0x8FU) != 0U) ||
        (HSUSBD_PacketSizeValid(endpoint->type, endpoint->packetSize) == 0U) ||
        (endpoint->bufferStart < HSUSBD_RAM_FIRST) || (endpoint->bufferStart >= HSUSBD_RAM_SIZE) ||
        ((endpoint->bufferStart & 3U) != 0U) ||
        (endpoint->packetSize > (HSUSBD_RAM_SIZE - endpoint->bufferStart)))
    {
        return SPL_ERR_PARAM;
    }
    if (!HSUSBD_IS_READY)
    {
        return SPL_ERR_STATE;
    }
    config = (number << 4) | ((endpoint->address >> 4) & HSUSBD_CFG_IN) | (endpoint->type << 1) |
             HSUSBD_CFG_OPEN;
    last = endpoint->bufferStart + ((endpoint->packetSize + 3U) & ~3U) - 1U;
    for (slot = 0U; slot < HSUSBD_SLOTS; slot++)
    {
        uint32_t other = (uint32_t)HSUSBD->EP[slot].EPCFG;

        if ((other & HSUSBD_CFG_OPEN) != 0U)
        {
            if ((slot == endpoint->slot) || (((other ^ config) & HSUSBD_CFG_ADDRESS) == 0U))
            {
                status = SPL_ERR_STATE;
            }
            else if ((endpoint->bufferStart <= HSUSBD->EP[slot].EPBUFEND) &&
                     (last >= HSUSBD->EP[slot].EPBUFST) && (status == SPL_OK))
            {
                status = SPL_ERR_PARAM;
            }
            else
            {
                /* no conflict with this one */
            }
        }
    }
    if (status != SPL_OK)
    {
        return status;
    }
    ep = &HSUSBD->EP[endpoint->slot];
    ep->EPINTEN = 0U;
    ep->EPBUFST = endpoint->bufferStart;
    ep->EPBUFEND = last;
    ep->EPMPS = endpoint->packetSize;
    if ((ep->EPBUFST != endpoint->bufferStart) || (ep->EPBUFEND != last) ||
        (ep->EPMPS != endpoint->packetSize))
    {
        return SPL_ERR_HW; /* never opened: it would use the memory of another endpoint */
    }
    ep->EPCFG = config;
    ep->EPRSPCTL = HSUSBD_RSP_FLUSH | HSUSBD_RSP_DATA0; /* after the configuration (TRM FLUSH) */
    ep->EPINTSTS = HSUSBD_EPT_CLEAR_ALL;                /* write-1-to-clear */
    if (ep->EPCFG != config)
    {
        ep->EPCFG = 0U; /* closed: it would use the memory of another endpoint */
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status HSUSBD_EndpointClose(uint32_t slot)
{
    SPL_REQUIRE(HSUSBD_CLOCK_ON, SPL_ERR_STATE);
    if (slot >= HSUSBD_SLOTS)
    {
        return SPL_ERR_PARAM;
    }
    HSUSBD_CloseSlot(slot);
    return SPL_OK;
}

SPL_Status HSUSBD_EndpointHalt(uint32_t slot, uint32_t halt)
{
    HSUSBD_EP_T *ep;
    uint32_t waits;

    SPL_REQUIRE(HSUSBD_CLOCK_ON, SPL_ERR_STATE);
    if ((slot >= HSUSBD_SLOTS) || (halt > 1U))
    {
        return SPL_ERR_PARAM;
    }
    ep = &HSUSBD->EP[slot];
    if (((ep->EPCFG & HSUSBD_CFG_OPEN) == 0U) || !HSUSBD_CONNECTED)
    {
        return SPL_ERR_STATE;
    }
    if (halt != 0U)
    {
        /* an OUT packet was acknowledged and stays; an IN packet has no owner any more */
        ep->EPRSPCTL =
            HSUSBD_RSP_HALT | (((ep->EPCFG & HSUSBD_CFG_IN) != 0U) ? HSUSBD_RSP_FLUSH : 0U);
    }
    else
    {
        waits = (uint32_t)(ep->EPRSPCTL & HSUSBD_RSP_WAITS);
        ep->EPRSPCTL = HSUSBD_RSP_DATA0;
        /* the write also takes back a short or zero-length packet that waits for the host: without
         * this it would never be sent and the endpoint never be free */
        if ((waits != 0U) && ((ep->EPINTSTS & HSUSBD_EPT_SENT) == 0U))
        {
            ep->EPRSPCTL = waits;
        }
    }
    return SPL_OK;
}

SPL_Status HSUSBD_EndpointWrite(uint32_t slot, const uint8_t *data, uint32_t length)
{
    HSUSBD_EP_T *ep;
    uint32_t response;

    SPL_REQUIRE(HSUSBD_CLOCK_ON, SPL_ERR_STATE);
    SPL_REQUIRE((data != NULL) || (length == 0U), SPL_ERR_PARAM);
    if (slot >= HSUSBD_SLOTS)
    {
        return SPL_ERR_PARAM;
    }
    ep = &HSUSBD->EP[slot];
    response = (uint32_t)ep->EPRSPCTL;
    if (((ep->EPCFG & (HSUSBD_CFG_OPEN | HSUSBD_CFG_IN)) != (HSUSBD_CFG_OPEN | HSUSBD_CFG_IN)) ||
        ((response & HSUSBD_RSP_HALT) != 0U) || !HSUSBD_CONNECTED)
    {
        return SPL_ERR_STATE;
    }
    if (length > ep->EPMPS)
    {
        return SPL_ERR_PARAM;
    }
    if (((ep->EPDATCNT & HSUSBD_COUNT_MASK) != 0U) || ((response & HSUSBD_RSP_WAITS) != 0U))
    {
        return SPL_WOULD_BLOCK;
    }
    ep->EPINTSTS = HSUSBD_EPT_SENT; /* write-1-to-clear */
    if (length == 0U)
    {
        ep->EPRSPCTL = HSUSBD_RSP_ZERO;
    }
    else
    {
        HSUSBD_PushBytes(&ep->EPDAT, &ep->EPDAT_BYTE, data, length);
        if (length < ep->EPMPS)
        {
            ep->EPRSPCTL = HSUSBD_RSP_SHORT; /* a full packet is sent without it */
        }
    }
    return SPL_OK;
}

SPL_Status HSUSBD_EndpointRead(uint32_t slot, uint8_t *buffer, uint32_t size, uint32_t *length)
{
    HSUSBD_EP_T *ep;
    uint32_t flagged;
    uint32_t count;

    SPL_REQUIRE(HSUSBD_CLOCK_ON, SPL_ERR_STATE);
    SPL_REQUIRE((buffer != NULL) && (length != NULL), SPL_ERR_PARAM);
    if (slot >= HSUSBD_SLOTS)
    {
        return SPL_ERR_PARAM;
    }
    ep = &HSUSBD->EP[slot];
    if (!HSUSBD_IS_READY || ((ep->EPCFG & (HSUSBD_CFG_OPEN | HSUSBD_CFG_IN)) != HSUSBD_CFG_OPEN))
    {
        return SPL_ERR_STATE;
    }
    if (size < ep->EPMPS)
    {
        return SPL_ERR_PARAM;
    }
    /* flag before count: a flag with an empty buffer is a zero-length packet */
    flagged = (uint32_t)(ep->EPINTSTS & HSUSBD_EPT_ARRIVED);
    count = (uint32_t)(ep->EPDATCNT & HSUSBD_COUNT_MASK);
    if ((flagged == 0U) && (count == 0U))
    {
        return SPL_WOULD_BLOCK;
    }
    /* before the read: an empty buffer takes the next packet at once, with its own flag */
    ep->EPINTSTS = HSUSBD_EPT_ARRIVED; /* write-1-to-clear */
    if (count > ep->EPMPS)
    {
        ep->EPRSPCTL = HSUSBD_RSP_FLUSH | (uint32_t)(ep->EPRSPCTL & HSUSBD_RSP_HALT);
        return SPL_ERR_HW;
    }
    HSUSBD_PopBytes(&ep->EPDAT, &ep->EPDAT_BYTE, buffer, count);
    *length = count;
    return SPL_OK;
}
