/* USBD driver, see Inc/m460_usbd.h and Docs/v0.1_USBD_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_usbd.h"
#include "m460_priv.h"

/* Packet memory: 8 bytes for the setup packet, then 64 bytes for every slot. */
#define USBD_RAM ((volatile uint8_t *)(USBD_BASE + 0x800U))
#define USBD_SETUP_SIZE 8U
#define USBD_RAM_SIZE 1536U
#if (USBD_SETUP_SIZE + (USBD_SLOT_COUNT * USBD_PACKET_MAX)) > USBD_RAM_SIZE
#error "USBD: the buffers of the slots pass the end of the packet memory"
#endif
#define USBD_SLOTS_OF_CHIP 25U
#define USBD_SLOTS_ALL (((uint32_t)1U << USBD_SLOT_COUNT) - 1U)

#define USBD_PHY_FIELDS (SYS_USBPHY_USBROLE_Msk | SYS_USBPHY_USBEN_Msk)
#define USBD_CLOCK_ON ((CLK->APBCLK0 & CLK_APBCLK0_USBDCKEN_Msk) != 0U)
#define USBD_SETUP_WAITS ((USBD->INTSTS & USBD_INTSTS_SETUP_Msk) != 0U)

/* PWRDN, not in the vendor header: 1 = the transceiver has power. */
#define USBD_ATTR_POWER_ON 0x200U

/* Controller on, pull-up on, byte access to the packet memory. Bit 6 is reserved and reads 1. */
#define USBD_ATTR_ON                                                                               \
    (USBD_ATTR_PHYEN_Msk | USBD_ATTR_USBEN_Msk | USBD_ATTR_DPPUEN_Msk | USBD_ATTR_POWER_ON |       \
     USBD_ATTR_BYTEM_Msk)
#define USBD_ATTR_RESERVED 0x40U

/* USBD_Init has been completed (reset value: off). */
#define USBD_IS_ON ((USBD->ATTR & USBD_ATTR_ON) == USBD_ATTR_ON)

#define USBD_FLAGS_CLEAR_ALL 0x8000001FU /* setup, SOF, wake-up, VBUS, USB, bus */
#define USBD_BUS_STATES 0x0FU            /* USBD_ATTR[3:0] = USBD_EVENT_RESET..TIMEOUT */

#define USBD_STATE_FIELD USBD_CFG_STATE_Msk
#define USBD_SLOT_IS_OUT ((uint32_t)1U << USBD_CFG_STATE_Pos)
#define USBD_SLOT_IS_IN ((uint32_t)2U << USBD_CFG_STATE_Pos)
#define USBD_SLOT_ENDPOINT (USBD_CFG_STATE_Msk | USBD_CFG_EPNUM_Msk)
#define USBD_DROP_PACKET USBD_CFGP_CLRRDY_Msk /* trigger, reads 0; SSTALL written 0 with it */

/* Bytes received, TRM 6.33.7; the mask of the vendor header is two bits short. */
#define USBD_RECEIVED 0x7FFU

/* Result codes of USBD_EPSTSn. */
#define USBD_CODE_OUT_DATA0 2U
#define USBD_CODE_OUT_DATA1 6U

SPL_Status USBD_PhyPowerOn(void)
{
    uint32_t phy = (uint32_t)SYS->USBPHY;

    if ((M460_RegistersUnlocked() == 0U) ||
        (((phy & SYS_USBPHY_USBEN_Msk) != 0U) && ((phy & SYS_USBPHY_USBROLE_Msk) != 0U)))
    {
        return SPL_ERR_STATE;
    }
    SYS->USBPHY = (phy & ~(uint32_t)USBD_PHY_FIELDS) | (uint32_t)SYS_USBPHY_USBEN_Msk;
    return ((SYS->USBPHY & USBD_PHY_FIELDS) == SYS_USBPHY_USBEN_Msk) ? SPL_OK : SPL_ERR_HW;
}

static void USBD_CloseSlot(uint32_t slot)
{
    USBD->EP[slot].CFG = 0U;
    USBD->EP[slot].CFGP = USBD_DROP_PACKET;
    USBD->EPINTSTS = (uint32_t)1U << slot; /* write-1-to-clear */
}

/* Endpoint 0: both directions without a packet, an event or a stall; toggle 1 gives DATA1. */
static void USBD_ControlReady(uint32_t toggle)
{
    uint32_t next = toggle << USBD_CFG_DSQSYNC_Pos;

    USBD->EP[USBD_SLOT_CONTROL_IN].CFGP = USBD_DROP_PACKET;
    USBD->EP[USBD_SLOT_CONTROL_OUT].CFGP = USBD_DROP_PACKET;
    USBD->EPINTSTS = 3U; /* write-1-to-clear */
    USBD->EP[USBD_SLOT_CONTROL_IN].CFG = USBD_CFG_CSTALL_Msk | USBD_SLOT_IS_IN | next;
    USBD->EP[USBD_SLOT_CONTROL_OUT].CFG = USBD_CFG_CSTALL_Msk | USBD_SLOT_IS_OUT | next;
}

SPL_Status USBD_Init(void)
{
    uint32_t slot;

    SPL_REQUIRE(USBD_CLOCK_ON, SPL_ERR_STATE);
    if ((SYS->USBPHY & USBD_PHY_FIELDS) != SYS_USBPHY_USBEN_Msk)
    {
        return SPL_ERR_STATE; /* no supply, or another role */
    }
    if ((USBD->SE0 & USBD_SE0_SE0_Msk) == 0U)
    {
        return SPL_ERR_STATE; /* the host sees a device that changes under its hands */
    }
    USBD->INTEN = 0U;
    for (slot = 0U; slot < USBD_SLOT_COUNT; slot++)
    {
        USBD_CloseSlot(slot);
        USBD->EP[slot].BUFSEG = USBD_SETUP_SIZE + (slot * USBD_PACKET_MAX);
    }
    for (slot = USBD_SLOT_COUNT; slot < USBD_SLOTS_OF_CHIP; slot++)
    {
        USBD_CloseSlot(slot);
    }
    USBD_ControlReady(0U);
    USBD->STBUFSEG = 0U;
    USBD->FADDR = 0U;
    USBD->ATTR = USBD_ATTR_ON | USBD_ATTR_RESERVED;
    if (!USBD_IS_ON ||
        (USBD->EP[USBD_SLOT_COUNT - 1U].BUFSEG !=
         (USBD_SETUP_SIZE + ((USBD_SLOT_COUNT - 1U) * USBD_PACKET_MAX))) ||
        (USBD->EP[USBD_SLOT_CONTROL_OUT].CFG != (USBD_CFG_CSTALL_Msk | USBD_SLOT_IS_OUT)))
    {
        USBD->ATTR = USBD_ATTR_RESERVED; /* off: Connect, transfers and settings: STATE */
        return SPL_ERR_HW;
    }
    USBD->INTSTS = USBD_FLAGS_CLEAR_ALL; /* write-1-to-clear */
    return SPL_OK;
}

SPL_Status USBD_Connect(void)
{
    SPL_REQUIRE(USBD_CLOCK_ON, SPL_ERR_STATE);
    if (!USBD_IS_ON)
    {
        return SPL_ERR_STATE; /* no USBD_Init */
    }
    USBD->SE0 = 0U;
    return SPL_OK;
}

SPL_Status USBD_Disconnect(void)
{
    SPL_REQUIRE(USBD_CLOCK_ON, SPL_ERR_STATE);
    USBD->SE0 = USBD_SE0_SE0_Msk;
    return SPL_OK;
}

SPL_Status USBD_ReadStatus(uint32_t *status)
{
    uint32_t value;

    SPL_REQUIRE(status != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(USBD_CLOCK_ON, SPL_ERR_STATE);
    value = ((USBD->VBUSDET & USBD_VBUSDET_VBUSDET_Msk) != 0U) ? USBD_STATUS_VBUS : 0U;
    value |= ((USBD->SE0 & USBD_SE0_SE0_Msk) == 0U) ? USBD_STATUS_CONNECTED : 0U;
    value |= ((USBD->ATTR & USBD_ATTR_SUSPEND_Msk) != 0U) ? USBD_STATUS_SUSPENDED : 0U;
    *status = value;
    return SPL_OK;
}

SPL_Status USBD_BusReset(void)
{
    uint32_t slot;

    SPL_REQUIRE(USBD_CLOCK_ON, SPL_ERR_STATE);
    if (!USBD_IS_ON)
    {
        return SPL_ERR_STATE;
    }
    for (slot = USBD_SLOT_FIRST; slot < USBD_SLOT_COUNT; slot++)
    {
        USBD_CloseSlot(slot);
    }
    USBD_ControlReady(0U);
    USBD->FADDR = 0U;
    USBD->INTSTS = USBD_INTSTS_SETUP_Msk; /* write-1-to-clear */
    (void)USBD->INTSTS; /* read-back: the clear has reached the register (METHOD 1.7) */
    return SPL_OK;
}

SPL_Status USBD_SetAddress(uint32_t address)
{
    if (address > 127U)
    {
        return SPL_ERR_PARAM;
    }
    SPL_REQUIRE(USBD_CLOCK_ON, SPL_ERR_STATE);
    if (!USBD_IS_ON)
    {
        return SPL_ERR_STATE;
    }
    USBD->FADDR = address;
    return SPL_OK;
}

SPL_Status USBD_ReadEvents(uint32_t *events, uint32_t *slots)
{
    uint32_t flags;
    uint32_t bus;
    uint32_t value = 0U;

    SPL_REQUIRE((events != NULL) && (slots != NULL), SPL_ERR_PARAM);
    SPL_REQUIRE(USBD_CLOCK_ON, SPL_ERR_STATE);
    flags = USBD->INTSTS;
    if ((flags & USBD_INTSTS_BUSIF_Msk) != 0U)
    {
        /* cleared here, between two reads of the state: a change after the first read is seen in
         * the second one or sets the flag again; a reset that comes and goes between the first
         * read and the end of the last handler is reported by its flag, not by its state */
        bus = USBD->ATTR;
        USBD->INTSTS = USBD_INTSTS_BUSIF_Msk; /* write-1-to-clear */
        bus |= USBD->ATTR;
        value = USBD_EVENT_BUS | (bus & USBD_BUS_STATES);
    }
    value |= ((flags & USBD_INTSTS_VBDETIF_Msk) != 0U) ? USBD_EVENT_VBUS : 0U;
    value |= ((flags & USBD_INTSTS_SOFIF_Msk) != 0U) ? USBD_EVENT_SOF : 0U;
    value |= ((flags & USBD_INTSTS_SETUP_Msk) != 0U) ? USBD_EVENT_SETUP : 0U;
    *events = value;
    *slots = USBD->EPINTSTS & USBD_SLOTS_ALL;
    return SPL_OK;
}

SPL_Status USBD_ClearEvents(uint32_t events, uint32_t slots)
{
    uint32_t flags;

    if (((events & ~(USBD_EVENT_BUS | USBD_EVENT_VBUS | USBD_EVENT_SOF)) != 0U) ||
        (slots > USBD_SLOTS_ALL))
    {
        return SPL_ERR_PARAM; /* the setup packet would be lost, or nothing would happen */
    }
    SPL_REQUIRE(USBD_CLOCK_ON, SPL_ERR_STATE);
    /* USBD_EVENT_BUS: USBD_ReadEvents has cleared it; a flag that is there now is a newer event */
    flags = ((events & USBD_EVENT_VBUS) != 0U) ? USBD_INTSTS_VBDETIF_Msk : 0U;
    flags |= ((events & USBD_EVENT_SOF) != 0U) ? USBD_INTSTS_SOFIF_Msk : 0U;
    USBD->INTSTS = flags;   /* write-1-to-clear */
    USBD->EPINTSTS = slots; /* write-1-to-clear */
    (void)USBD->EPINTSTS;   /* read-back: the clear has reached the register (METHOD 1.7) */
    return SPL_OK;
}

SPL_Status USBD_SetInterrupts(uint32_t interrupts)
{
    if ((interrupts & ~USBD_INTERRUPT_ALL) != 0U)
    {
        return SPL_ERR_PARAM;
    }
    SPL_REQUIRE(USBD_CLOCK_ON, SPL_ERR_STATE);
    if ((interrupts != 0U) && !USBD_IS_ON)
    {
        return SPL_ERR_STATE;
    }
    USBD->INTEN = interrupts;
    return (USBD->INTEN == interrupts) ? SPL_OK : SPL_ERR_HW;
}

SPL_Status USBD_ReadSetup(uint8_t setup[8])
{
    uint32_t n;

    SPL_REQUIRE(setup != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(USBD_CLOCK_ON, SPL_ERR_STATE);
    if (!USBD_IS_ON)
    {
        return SPL_ERR_STATE;
    }
    if (!USBD_SETUP_WAITS)
    {
        return SPL_WOULD_BLOCK;
    }
    USBD->INTSTS = USBD_INTSTS_SETUP_Msk; /* write-1-to-clear, before the data is read */
    USBD_ControlReady(1U);
    for (n = 0U; n < USBD_SETUP_SIZE; n++)
    {
        setup[n] = USBD_RAM[n];
    }
    return USBD_SETUP_WAITS ? SPL_WOULD_BLOCK : SPL_OK; /* overwritten during the read */
}

SPL_Status USBD_ControlStall(void)
{
    SPL_REQUIRE(USBD_CLOCK_ON, SPL_ERR_STATE);
    if (!USBD_IS_ON || USBD_SETUP_WAITS)
    {
        return SPL_ERR_STATE; /* not initialised, or the refusal belongs to the old request */
    }
    USBD->EP[USBD_SLOT_CONTROL_IN].CFGP = USBD_CFGP_SSTALL_Msk | USBD_DROP_PACKET;
    USBD->EP[USBD_SLOT_CONTROL_OUT].CFGP = USBD_CFGP_SSTALL_Msk | USBD_DROP_PACKET;
    return SPL_OK;
}

static uint32_t USBD_IsFreeSlot(uint32_t slot)
{
    return ((slot >= USBD_SLOT_FIRST) && (slot < USBD_SLOT_COUNT)) ? 1U : 0U;
}

SPL_Status USBD_EndpointOpen(uint32_t slot, uint32_t address)
{
    uint32_t endpoint = address & USBD_CFG_EPNUM_Msk;
    uint32_t n;

    if ((USBD_IsFreeSlot(slot) == 0U) || (endpoint == 0U) ||
        ((address & ~(0x80U | USBD_CFG_EPNUM_Msk)) != 0U))
    {
        return SPL_ERR_PARAM;
    }
    SPL_REQUIRE(USBD_CLOCK_ON, SPL_ERR_STATE);
    endpoint |= ((address & 0x80U) != 0U) ? USBD_SLOT_IS_IN : USBD_SLOT_IS_OUT;
    if (!USBD_IS_ON || ((USBD->EP[slot].CFG & USBD_STATE_FIELD) != 0U))
    {
        return SPL_ERR_STATE; /* open: its packet would change hands */
    }
    for (n = USBD_SLOT_FIRST; n < USBD_SLOT_COUNT; n++)
    {
        if ((USBD->EP[n].CFG & USBD_SLOT_ENDPOINT) == endpoint)
        {
            return SPL_ERR_STATE; /* two slots would answer one token */
        }
    }
    USBD->EP[slot].CFGP = USBD_DROP_PACKET;
    USBD->EPINTSTS = (uint32_t)1U << slot; /* write-1-to-clear */
    USBD->EP[slot].CFG = endpoint;
    return (USBD->EP[slot].CFG == endpoint) ? SPL_OK : SPL_ERR_HW;
}

SPL_Status USBD_EndpointClose(uint32_t slot)
{
    if (USBD_IsFreeSlot(slot) == 0U)
    {
        return SPL_ERR_PARAM;
    }
    SPL_REQUIRE(USBD_CLOCK_ON, SPL_ERR_STATE);
    USBD_CloseSlot(slot);
    return SPL_OK;
}

SPL_Status USBD_EndpointHalt(uint32_t slot, uint32_t halt)
{
    uint32_t config;

    if ((USBD_IsFreeSlot(slot) == 0U) || (halt > 1U))
    {
        return SPL_ERR_PARAM;
    }
    SPL_REQUIRE(USBD_CLOCK_ON, SPL_ERR_STATE);
    config = USBD->EP[slot].CFG;
    if (!USBD_IS_ON || ((config & USBD_STATE_FIELD) == 0U))
    {
        return SPL_ERR_STATE;
    }
    USBD->EP[slot].CFGP = USBD_DROP_PACKET | (halt << USBD_CFGP_SSTALL_Pos);
    USBD->EPINTSTS = (uint32_t)1U << slot; /* write-1-to-clear: a received packet goes too */
    (void)USBD->EPINTSTS; /* read-back: the clear has reached the register (METHOD 1.7) */
    if (halt == 0U)
    {
        USBD->EP[slot].CFG = config & ~USBD_CFG_DSQSYNC_Msk; /* DATA0 (USB 2.0 9.4.5) */
    }
    return SPL_OK;
}

/* SPL_OK: the controller is on, slot is open in the direction state, not halted, and no new setup
 * packet waits. */
static SPL_Status USBD_SlotUsable(uint32_t slot, uint32_t state)
{
    if (!USBD_IS_ON || ((USBD->EP[slot].CFG & USBD_STATE_FIELD) != state))
    {
        return SPL_ERR_STATE;
    }
    if ((USBD->EP[slot].CFGP & USBD_CFGP_SSTALL_Msk) != 0U)
    {
        return SPL_ERR_STATE;
    }
    if ((slot < USBD_SLOT_FIRST) && USBD_SETUP_WAITS)
    {
        return SPL_ERR_STATE; /* this packet belongs to the old request */
    }
    return SPL_OK;
}

/* The write that makes a packet ready, the last one of its call. A setup packet that comes while
 * the call runs takes the packet back: it would answer the new request with the old data. */
static SPL_Status USBD_PacketReady(uint32_t slot, uint32_t length)
{
    if ((slot >= USBD_SLOT_FIRST) || !USBD_SETUP_WAITS)
    {
        USBD->EP[slot].MXPLD = length;
        if ((slot >= USBD_SLOT_FIRST) || !USBD_SETUP_WAITS)
        {
            return SPL_OK;
        }
        USBD->EP[slot].CFGP = USBD_DROP_PACKET;
    }
    return SPL_ERR_STATE;
}

SPL_Status USBD_EndpointWrite(uint32_t slot, const uint8_t *data, uint32_t length)
{
    volatile uint8_t *ram;
    uint32_t n;

    if ((slot >= USBD_SLOT_COUNT) || (length > USBD_PACKET_MAX))
    {
        return SPL_ERR_PARAM;
    }
    SPL_REQUIRE((data != NULL) || (length == 0U), SPL_ERR_PARAM);
    SPL_REQUIRE(USBD_CLOCK_ON, SPL_ERR_STATE);
    if (USBD_SlotUsable(slot, USBD_SLOT_IS_IN) != SPL_OK)
    {
        return SPL_ERR_STATE;
    }
    ram = &USBD_RAM[USBD_SETUP_SIZE + (slot * USBD_PACKET_MAX)];
    for (n = 0U; n < length; n++)
    {
        ram[n] = data[n];
    }
    return USBD_PacketReady(slot, length);
}

SPL_Status USBD_EndpointPrepare(uint32_t slot, uint32_t size)
{
    if ((slot >= USBD_SLOT_COUNT) || (size > USBD_PACKET_MAX))
    {
        return SPL_ERR_PARAM; /* above: the next buffer would be overwritten */
    }
    SPL_REQUIRE(USBD_CLOCK_ON, SPL_ERR_STATE);
    if ((USBD_SlotUsable(slot, USBD_SLOT_IS_OUT) != SPL_OK) ||
        ((USBD->EPINTSTS & ((uint32_t)1U << slot)) != 0U))
    {
        return SPL_ERR_STATE;
    }
    return USBD_PacketReady(slot, size);
}

/* Result code of the last transaction of a slot. */
static uint32_t USBD_Code(uint32_t slot)
{
    uint32_t value;

    if (slot < 8U)
    {
        value = USBD->EPSTS0;
    }
    else if (slot < 16U)
    {
        value = USBD->EPSTS1;
    }
    else
    {
        value = USBD->EPSTS2;
    }
    return (value >> ((slot % 8U) * 4U)) & 0xFU;
}

SPL_Status USBD_EndpointRead(uint32_t slot, uint8_t *buffer, uint32_t size, uint32_t *length,
                             uint32_t *toggle)
{
    const volatile uint8_t *ram;
    uint32_t count;
    uint32_t code;
    uint32_t n;

    if (slot >= USBD_SLOT_COUNT)
    {
        return SPL_ERR_PARAM;
    }
    SPL_REQUIRE((buffer != NULL) && (length != NULL) && (toggle != NULL), SPL_ERR_PARAM);
    SPL_REQUIRE(USBD_CLOCK_ON, SPL_ERR_STATE);
    if (!USBD_IS_ON || ((USBD->EP[slot].CFG & USBD_STATE_FIELD) != USBD_SLOT_IS_OUT))
    {
        return SPL_ERR_STATE;
    }
    if ((USBD->EPINTSTS & ((uint32_t)1U << slot)) == 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    code = USBD_Code(slot);
    count = USBD->EP[slot].MXPLD & USBD_RECEIVED;
    if ((count > USBD_PACKET_MAX) ||
        ((code != USBD_CODE_OUT_DATA0) && (code != USBD_CODE_OUT_DATA1)))
    {
        USBD->EPINTSTS = (uint32_t)1U << slot; /* write-1-to-clear */
        (void)USBD->EPINTSTS; /* read-back: the clear has reached the register (METHOD 1.7) */
        return SPL_ERR_HW;
    }
    if (count > size)
    {
        return SPL_ERR_PARAM; /* would pass the end of buffer */
    }
    ram = &USBD_RAM[USBD_SETUP_SIZE + (slot * USBD_PACKET_MAX)];
    for (n = 0U; n < count; n++)
    {
        buffer[n] = ram[n];
    }
    *length = count;
    *toggle = (code == USBD_CODE_OUT_DATA1) ? 1U : 0U;
    USBD->EPINTSTS = (uint32_t)1U << slot; /* write-1-to-clear */
    (void)USBD->EPINTSTS; /* read-back: the clear has reached the register (METHOD 1.7) */
    return SPL_OK;
}
