#ifndef M460_USBD_H
#define M460_USBD_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* USBD driver: USB full-speed device controller, packet level (TRM M463/M467 Rev 1.03 section 6.33,
 * Docs/v0.1_USBD_CONTRACT.md). The high-speed controller has its own driver (HSUSBD) and its own
 * connector; both can work at the same time.
 *
 * One call moves one packet. Descriptors, standard requests and the split of transfers into packets
 * belong to the USB stack above.
 *
 * Slots: the controller has endpoint units ("slots"), each one direction. Slot 0 is endpoint 0 IN,
 * slot 1 endpoint 0 OUT, slots 2..22 are free. Every slot owns 64 bytes of the packet memory, so
 * buffers cannot overlap.
 *
 * Bring-up: kernel clock 48 MHz (CLK_KERNEL_USBD), register lock open, USBD_PhyPowerOn,
 * CLK_PERIPH_USBD clock, SYS_ResetPeripheral, pins USB_VBUS, USB_D-, USB_D+, USBD_Init, interrupts,
 * USBD_Connect while VBUS is there. At USBD_EVENT_RESET: USBD_BusReset. At USBD_EVENT_SETUP:
 * USBD_ReadSetup, then
 *   IN data:  USBD_EndpointPrepare(1) for the status, USBD_EndpointWrite(0) per packet
 *   OUT data: USBD_EndpointPrepare(1) and USBD_EndpointRead(1) per packet, USBD_EndpointWrite(0)
 *             with length 0 for the status
 *   no data:  USBD_EndpointWrite(0) with length 0
 * or USBD_ControlStall. At SET_CONFIGURATION: USBD_EndpointOpen.
 *
 * The chip does not show whether a packet still waits in a slot. After USBD_EndpointWrite or
 * USBD_EndpointPrepare the caller leaves the slot alone until its event comes; halt, close, a new
 * setup packet and a bus reset take a waiting packet back.
 *
 * Not in v0.1: isochronous endpoints, double buffers, remote wake-up, wake-up from power-down, link
 * power management, events for refused IN tokens.
 *
 * The chip reports a received packet above the prepared size in one flag for all slots (USBD_EPSTS
 * OV); the driver cannot tell whose it is and does not read it.
 *
 * Check level: module clock and NULL checks are FULL only. Slots, addresses, lengths and the state
 * of the controller and of a slot are checked at every level.
 *
 * Concurrency: one context, normally USBD_IRQHandler, calls all functions; a call from another
 * context needs that interrupt masked. */

#define USBD_PACKET_MAX 64U
#define USBD_SLOT_CONTROL_IN 0U
#define USBD_SLOT_CONTROL_OUT 1U
#define USBD_SLOT_FIRST 2U
#define USBD_SLOT_COUNT 23U

/* USBD_ReadStatus */
#define USBD_STATUS_VBUS 0x01U      /* level at the USB_VBUS pin, not debounced */
#define USBD_STATUS_CONNECTED 0x02U /* pull-up visible to the host */
#define USBD_STATUS_SUSPENDED 0x04U /* bus idle for more than 3 ms */

/* Events of USBD_ReadEvents. The first four are states of the bus: they are read together with the
 * event of their change. Two of them can come together when one followed the other; the order is
 * not known: after SUSPEND with RESUME ask USBD_ReadStatus whether the bus is suspended now. */
#define USBD_EVENT_RESET 0x01U /* the host holds the bus in reset, at least 10 ms */
#define USBD_EVENT_SUSPEND 0x02U
#define USBD_EVENT_RESUME 0x04U
#define USBD_EVENT_TIMEOUT 0x08U /* no answer of the host within 18 bit times */
#define USBD_EVENT_BUS 0x10U     /* one of the four above changed */
#define USBD_EVENT_VBUS 0x20U    /* VBUS came or went, debounced 10 ms */
#define USBD_EVENT_SOF 0x40U
#define USBD_EVENT_SETUP 0x80U /* cleared only by USBD_ReadSetup */

/* USBD_SetInterrupts */
#define USBD_INTERRUPT_BUS 0x01U
#define USBD_INTERRUPT_TRANSFER 0x02U /* setup and every slot */
#define USBD_INTERRUPT_VBUS 0x04U
#define USBD_INTERRUPT_SOF 0x10U
#define USBD_INTERRUPT_ALL 0x17U

#ifdef __cplusplus
extern "C"
{
#endif

/* Role device and supply of the PHY (and its 3.3 V regulator) on.
 * STATE: register lock closed; the PHY is on with another role.
 * HW: the setting does not read back.
 * Caller: the OTG and the USB host controller do not use the PHY. */
/* Level: STATE[r] HW[r] */
SPL_Status USBD_PhyPowerOn(void);

/* Everything off and known: not connected, address 0, no endpoint but endpoint 0, no interrupt, no
 * old flag.
 * Write order: disconnected; interrupts off; slots; controller on; flags cleared.
 * STATE: the module clock is off (FULL); USBD_PhyPowerOn was not called; connected.
 * HW: the controller enable, the last buffer or the setting of endpoint 0 does not read back (these
 * three are compared, not every register).
 * State on failure: STATE writes nothing. HW: disconnected and off: every call answers STATE until
 * USBD_Init succeeds, except USBD_PhyPowerOn, and USBD_Disconnect, USBD_ReadStatus,
 * USBD_ReadEvents, USBD_ClearEvents, USBD_EndpointClose and USBD_SetInterrupts(0), which only read,
 * clear or switch off.
 * Caller: kernel clock 48 MHz within 0.25 % (HXT through the PLL, or HIRC48M with trim): a wrong
 * clock is not visible here, the host sees a device that does not answer. */
/* Level: STATE[F,r] HW[r] */
SPL_Status USBD_Init(void);

/* The host sees the device.
 * STATE: the module clock is off (FULL); not initialised.
 * Caller: only while VBUS is present (USB 2.0 7.1.5); interrupts are set up before. */
/* Level: STATE[F,r] */
SPL_Status USBD_Connect(void);

/* The host sees the device go.
 * STATE: the module clock is off (FULL).
 * Caller: USBD_Init before the next USBD_Connect; at least 100 ms apart, or the host may miss it.
 */
/* Level: STATE[F] */
SPL_Status USBD_Disconnect(void);

/* USBD_STATUS_*.
 * PARAM: status is NULL (FULL).
 * STATE: the module clock is off (FULL).
 * Caller: VBUS must be stable for some time; with an open pin it can read 1 for a while. */
/* Level: PARAM[F] STATE[F] */
SPL_Status USBD_ReadStatus(uint32_t *status);

/* At USBD_EVENT_RESET: address 0, every endpoint but 0 closed, waiting packets and flags dropped.
 * STATE: the module clock is off (FULL); not initialised.
 * Caller: within 10 ms after the event, the first request may come after that (USB 2.0 7.1.7.5)
 * and would be dropped with the old flags. */
/* Level: STATE[F,r] */
SPL_Status USBD_BusReset(void);

/* Device address 0..127, valid at once.
 * PARAM: above 127.
 * STATE: the module clock is off (FULL); not initialised.
 * Caller: after the status packet of SET_ADDRESS is sent, it still has the old address. */
/* Level: PARAM[r] STATE[F,r] */
SPL_Status USBD_SetAddress(uint32_t address);

/* USBD_EVENT_*, and bit n of slots set: slot n sent or received its packet. Takes USBD_EVENT_BUS:
 * it is cleared by this call, so a bus reset during the handler is a new event. Nothing else is
 * cleared. Events whose interrupt is off are reported too.
 * PARAM: a pointer is NULL (FULL).
 * STATE: the module clock is off (FULL).
 * Caller: serve the bus first, then the slots, then the setup packet: that is the order on the bus
 * when the interrupt was late. */
/* Level: PARAM[F] STATE[F] */
SPL_Status USBD_ReadEvents(uint32_t *events, uint32_t *slots);

/* Clears USBD_EVENT_VBUS and SOF, and the events of the slots. USBD_EVENT_BUS is allowed and does
 * nothing, USBD_ReadEvents has cleared it. Both masks may be 0: USBD_ReadEvents gives them so when
 * only a setup packet waits (rule for handlers, Docs/CHECK_LEVEL.md).
 * PARAM: another event; a slot that does not exist.
 * STATE: the module clock is off (FULL).
 * Caller: of an OUT slot only to drop its packet, USBD_EndpointRead clears the event. */
/* Level: PARAM[r] STATE[F] */
SPL_Status USBD_ClearEvents(uint32_t events, uint32_t slots);

/* Enables the interrupts in the mask (USBD_INTERRUPT_*) and disables the others (USBD_IRQn).
 * PARAM: a bit outside USBD_INTERRUPT_ALL.
 * STATE: the module clock is off (FULL); interrupts is not 0 and not initialised.
 * HW: the setting does not read back.
 * Caller: the module clock is on also for interrupts = 0: at FAST the call writes to a module
 * without a clock and answers OK. Enables USBD_IRQn in the NVIC. Events that wait give an interrupt
 * at once: read and clear old ones before. */
/* Level: PARAM[r] STATE[F,r] HW[r] */
SPL_Status USBD_SetInterrupts(uint32_t interrupts);

/* Setup packet of 8 bytes. Ends the last control transfer: its packets, events and the stall are
 * dropped; both directions of endpoint 0 go on with DATA1.
 * PARAM: setup is NULL (FULL).
 * STATE: the module clock is off (FULL); not initialised.
 * WOULD_BLOCK: none, or a newer one arrived during the read: setup is not valid, call again.
 * Caller: none */
/* Level: PARAM[F] STATE[F,r] WOULD_BLOCK[r] */
SPL_Status USBD_ReadSetup(uint8_t setup[8]);

/* Refuses the request: STALL on both directions of endpoint 0 until the next setup packet.
 * STATE: the module clock is off (FULL); not initialised; a new setup packet waits.
 * Caller: none */
/* Level: STATE[F,r] */
SPL_Status USBD_ControlStall(void);

/* Opens slot 2..22 for an endpoint: no packet, no event, next packet DATA0. address as in the
 * descriptor: 0x01..0x0F OUT, 0x81..0x8F IN. Bulk and interrupt endpoints are the same here.
 * PARAM: slot or address outside its range.
 * STATE: the module clock is off (FULL); not initialised; the slot is open; the address is open in
 * another slot.
 * HW: the setting does not read back.
 * State on failure: PARAM and STATE write nothing.
 * Caller: the packet size of the descriptor, 64 at most, is not known to the driver: no
 * USBD_EndpointWrite above it. An OUT endpoint needs USBD_EndpointPrepare. */
/* Level: PARAM[r] STATE[F,r] HW[r] */
SPL_Status USBD_EndpointOpen(uint32_t slot, uint32_t address);

/* Closes slot 2..22; its packet and its event are dropped.
 * PARAM: slot outside its range.
 * STATE: the module clock is off (FULL).
 * Caller: none */
/* Level: PARAM[r] STATE[F] */
SPL_Status USBD_EndpointClose(uint32_t slot);

/* halt 1: STALL. halt 0: normal, next packet DATA0. A waiting or received packet and its
 * event are dropped both times.
 * PARAM: slot outside 2..22; halt above 1.
 * STATE: the module clock is off (FULL); not initialised; the slot is not open.
 * Caller: after halt 0 give the packet or prepare the slot again. An OUT packet whose transfer had
 * begun before the call can still arrive after it: take or clear its event before the slot is used
 * again. */
/* Level: PARAM[r] STATE[F,r] */
SPL_Status USBD_EndpointHalt(uint32_t slot, uint32_t halt);

/* Gives one IN packet to the controller, 0..64 bytes; its event comes when the host has it.
 * PARAM: slot above 22; length above 64; data is NULL with a length (FULL).
 * STATE: the module clock is off (FULL); not initialised; the slot is not an open IN slot, or it is
 * halted; slot 0: a new setup packet waits or came during the call (the packet is taken back).
 * Caller: the event of the last packet has come (and is cleared), the chip would send a mixture. */
/* Level: PARAM[F,r] STATE[F,r] */
SPL_Status USBD_EndpointWrite(uint32_t slot, const uint8_t *data, uint32_t length);

/* Lets an OUT slot take one packet of at most size bytes.
 * PARAM: slot above 22; size above 64.
 * STATE: the module clock is off (FULL); not initialised; the slot is not an open OUT slot, or it
 * is halted; its last packet was not read; slot 1: a new setup packet waits or came during the
 * call.
 * Caller: size is the packet size of the descriptor, also for the status stage. */
/* Level: PARAM[r] STATE[F,r] */
SPL_Status USBD_EndpointPrepare(uint32_t slot, uint32_t size);

/* Takes one OUT packet; *length 0 is a zero-length packet. *toggle: 0 for DATA0, 1 for DATA1.
 * PARAM: slot above 22; a pointer is NULL (FULL); the packet has more than size bytes: it stays.
 * STATE: the module clock is off (FULL); not initialised; the slot is not an open OUT slot.
 * WOULD_BLOCK: no packet.
 * HW: the controller reports more than 64 bytes, or no reception; the event is cleared.
 * Caller: the same toggle twice in a row is a packet that the host repeated because it did not see
 * the acknowledge: prepare the slot again without using the data. Afterwards
 * USBD_EndpointPrepare for the next packet. */
/* Level: PARAM[F,r] STATE[F,r] HW[r] WOULD_BLOCK[r] */
SPL_Status USBD_EndpointRead(uint32_t slot, uint8_t *buffer, uint32_t size, uint32_t *length,
                             uint32_t *toggle);

#ifdef __cplusplus
}
#endif

#endif /* M460_USBD_H */
