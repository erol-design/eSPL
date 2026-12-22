#ifndef M460_HSUSBD_H
#define M460_HSUSBD_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* HSUSBD driver: USB 2.0 high-speed device controller, packet level (TRM M463/M467 Rev 1.03
 * section 6.34, Docs/v0.1_HSUSBD_CONTRACT.md).
 *
 * One call moves one packet. Descriptors, standard requests and the split of transfers into packets
 * belong to the USB stack above.
 *
 * Bring-up: HXT running, register lock open, HSUSBD_PhyPowerOn, 10 us, HSUSBD_PhyActivate, then
 * CLK_PERIPH_HSUSBD clock and SYS_ResetPeripheral. HSUSBD_Init until it is not BUSY, interrupts,
 * HSUSBD_Connect while VBUS is there. At HSUSBD_BUS_RESET: HSUSBD_BusReset. At HSUSBD_CTL_SETUP:
 * HSUSBD_ReadSetup, the data stage packet by packet, then HSUSBD_ControlStatus or
 * HSUSBD_ControlStall. At SET_CONFIGURATION: HSUSBD_EndpointOpen.
 * Disconnect: SYS_ResetPeripheral(SYS_RESET_HSUSBD), then HSUSBD_Init again. At high speed the host
 * does not see the pull-up alone go away.
 *
 * Not in v0.1: the DMA of the controller, isochronous endpoints, buffers of several packets,
 * remote wake-up, test modes, charger detection, PHY off.
 *
 * Check level: module clock and NULL checks are FULL only. Values, buffer ranges and endpoint state
 * are checked at every level. The PHY supply is checked by HSUSBD_Init and the PHY functions only:
 * any other call while the supply is off stops the core (the bus does not answer).
 *
 * Concurrency: one context, normally USBD20_IRQHandler, calls all functions; a call from another
 * context needs that interrupt masked. */

#define HSUSBD_SPEED_FULL 0U /* stays at full speed */
#define HSUSBD_SPEED_HIGH 1U /* asks the host for high speed */

/* HSUSBD_ReadStatus */
#define HSUSBD_STATUS_HIGH_SPEED 0x01U /* settled speed, valid after a bus reset */
#define HSUSBD_STATUS_CONNECTED 0x02U  /* pull-up on */
#define HSUSBD_STATUS_VBUS 0x04U       /* VBUS present (HSUSB_VBUS input) */

/* Event sources: argument source, and bit number of the mask of HSUSBD_ReadSources. */
#define HSUSBD_SOURCE_BUS 0U
#define HSUSBD_SOURCE_CONTROL 1U
#define HSUSBD_SOURCE_ENDPOINT(slot) ((slot) + 2U)

/* Flags of HSUSBD_SOURCE_BUS */
#define HSUSBD_BUS_SOF 0x001U
#define HSUSBD_BUS_RESET 0x002U /* end of a bus reset */
#define HSUSBD_BUS_RESUME 0x004U
#define HSUSBD_BUS_SUSPEND 0x008U
#define HSUSBD_BUS_HIGH_SPEED 0x010U /* high speed settled */
#define HSUSBD_BUS_VBUS 0x100U       /* VBUS changed */
#define HSUSBD_BUS_ALL 0x11FU

/* Flags of HSUSBD_SOURCE_CONTROL */
#define HSUSBD_CTL_SETUP 0x002U    /* cleared only by HSUSBD_ReadSetup */
#define HSUSBD_CTL_IN_TOKEN 0x008U /* the host asks for data: HSUSBD_ControlWrite */
#define HSUSBD_CTL_SENT 0x020U     /* data packet sent and acknowledged */
#define HSUSBD_CTL_RECEIVED 0x040U /* data packet arrived: HSUSBD_ControlRead */
#define HSUSBD_CTL_STALLED 0x100U
#define HSUSBD_CTL_ERROR 0x200U
#define HSUSBD_CTL_STATUS_DONE 0x400U /* status stage done */
#define HSUSBD_CTL_ALL 0x76AU

/* Flags of HSUSBD_SOURCE_ENDPOINT(slot) */
#define HSUSBD_EPT_SENT 0x0008U     /* packet sent and acknowledged */
#define HSUSBD_EPT_RECEIVED 0x0010U /* packet arrived: HSUSBD_EndpointRead clears it */
#define HSUSBD_EPT_NAK 0x0100U
#define HSUSBD_EPT_STALLED 0x0200U
#define HSUSBD_EPT_ERROR 0x0800U
#define HSUSBD_EPT_ALL 0x0B18U

#define HSUSBD_SLOTS 12U          /* endpoint units EPA..EPL */
#define HSUSBD_CONTROL_PACKET 64U /* packet size of endpoint 0 at both speeds */
#define HSUSBD_RAM_FIRST 64U      /* packet RAM: 0..63 belong to endpoint 0 */
#define HSUSBD_RAM_SIZE 4096U

#define HSUSBD_TYPE_BULK 1U
#define HSUSBD_TYPE_INTERRUPT 2U

typedef struct
{
    uint32_t slot;        /* 0..11 */
    uint32_t address;     /* as in the descriptor: 0x01..0x0F OUT, 0x81..0x8F IN */
    uint32_t type;        /* HSUSBD_TYPE_* */
    uint32_t packetSize;  /* bulk 8, 16, 32, 64 or 512; interrupt 4..1024 */
    uint32_t bufferStart; /* packet RAM, multiple of 4, 64 or more; packetSize bytes are used */
} HSUSBD_EndpointTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* Role device and supply of the PHY on.
 * STATE: register lock closed; the PHY has another role or is on already.
 * HW: the setting does not read back.
 * Caller: 10 us later HSUSBD_PhyActivate. Once on, the supply stays on: with the supply off every
 * access to the controller stops the core until a reset of the chip. */
/* Level: STATE[r] HW[r] */
SPL_Status HSUSBD_PhyPowerOn(void);

/* PHY out of suspend.
 * STATE: register lock closed; HSUSBD_PhyPowerOn was not called.
 * HW: the setting does not read back.
 * Caller: 10 us after HSUSBD_PhyPowerOn. */
/* Level: STATE[r] HW[r] */
SPL_Status HSUSBD_PhyActivate(void);

/* PHY clock on, then everything else off: not connected, address 0, no endpoint, no interrupt, no
 * old flag. speed: HSUSBD_SPEED_*.
 * PARAM: other speed.
 * STATE: the PHY is not active; the module clock is off (FULL); already connected (reset the module
 * first).
 * BUSY: the PHY clock is not stable yet: call again.
 * HW: a setting does not read back.
 * State on failure: PARAM and STATE write nothing. HW: not connected, every call
 * answers STATE until HSUSBD_Init succeeds, except HSUSBD_ReadStatus, HSUSBD_ReadSources,
 * HSUSBD_ReadFlags, HSUSBD_ClearFlags, HSUSBD_SetInterrupts with flags 0 and HSUSBD_EndpointClose,
 * which only read, clear or switch off.
 * Caller: bound the number of calls; without HXT it stays BUSY. */
/* Level: PARAM[r] STATE[F,r] HW[r] BUSY[r] */
SPL_Status HSUSBD_Init(uint32_t speed);

/* D+ pull-up on: the host sees the device.
 * STATE: the module clock is off (FULL); not initialised.
 * Caller: only while VBUS is present (USB 2.0 7.1.5); interrupts are set up before. */
/* Level: STATE[F,r] */
SPL_Status HSUSBD_Connect(void);

/* HSUSBD_STATUS_*.
 * PARAM: status is NULL (FULL).
 * STATE: the module clock is off (FULL).
 * Caller: none */
/* Level: PARAM[F] STATE[F] */
SPL_Status HSUSBD_ReadStatus(uint32_t *status);

/* After HSUSBD_BUS_RESET: address 0, every endpoint closed, endpoint 0 empty and ready.
 * STATE: the module clock is off (FULL); not initialised.
 * Caller: clear HSUSBD_BUS_RESET before this call; serve it within 10 ms, the first request may
 * come after that (USB 2.0 7.1.7.5) and would be dropped with the old flags. */
/* Level: STATE[F,r] */
SPL_Status HSUSBD_BusReset(void);

/* Device address 0..127, valid at once.
 * PARAM: above 127.
 * STATE: the module clock is off (FULL); not initialised.
 * Caller: after HSUSBD_CTL_STATUS_DONE of SET_ADDRESS, whose status stage still has the old one. */
/* Level: PARAM[r] STATE[F,r] */
SPL_Status HSUSBD_SetAddress(uint32_t address);

/* Bit n set: an enabled flag of source n waits (HSUSBD_SOURCE_*).
 * PARAM: sources is NULL (FULL).
 * STATE: the module clock is off (FULL).
 * Caller: serve bus, then endpoints, then control: that is the order on the bus when the interrupt
 * was late. */
/* Level: PARAM[F] STATE[F] */
SPL_Status HSUSBD_ReadSources(uint32_t *sources);

/* Flags of one source, also those that are not enabled.
 * PARAM: source above 13; flags is NULL (FULL).
 * STATE: the module clock is off (FULL).
 * Caller: none */
/* Level: PARAM[F,r] STATE[F] */
SPL_Status HSUSBD_ReadFlags(uint32_t source, uint32_t *flags);

/* Clears flags of one source; 0 is allowed and clears nothing.
 * PARAM: source above 13; flags has a flag the source does not have; HSUSBD_CTL_SETUP.
 * STATE: the module clock is off (FULL).
 * Caller: the flags RECEIVED are cleared by the read functions; cleared here, a packet may stay
 * unseen. */
/* Level: PARAM[r] STATE[F] */
SPL_Status HSUSBD_ClearFlags(uint32_t source, uint32_t flags);

/* Enables the interrupts in flags and disables the others of this source (USBD20_IRQn).
 * PARAM: source above 13; a flag the source does not have.
 * STATE: the module clock is off (FULL); flags is not 0 and the controller is not initialised.
 * HW: the setting or the global enable bit (GINTEN) does not read back. State on failure: PARAM
 * and STATE write nothing; HW: the own and the global enable of the source are written 0.
 * Caller: flags that are set give an interrupt at once. */
/* Level: PARAM[r] STATE[F,r] HW[r] */
SPL_Status HSUSBD_SetInterrupts(uint32_t source, uint32_t flags);

/* Setup packet of 8 bytes. Ends the last control transfer; the status stage is held until
 * HSUSBD_ControlStatus.
 * PARAM: setup is NULL (FULL).
 * STATE: the module clock is off (FULL); not initialised.
 * WOULD_BLOCK: none, or a newer one arrived during the read: setup is not valid, call again.
 * Caller: none */
/* Level: PARAM[F] STATE[F,r] WOULD_BLOCK[r] */
SPL_Status HSUSBD_ReadSetup(uint8_t setup[8]);

/* Next packet of an IN data stage, 0..64 bytes; 0 is a zero-length packet.
 * PARAM: length above 64; data is NULL with a length (FULL).
 * STATE: the module clock is off (FULL); not initialised; a new setup packet waits.
 * WOULD_BLOCK: the host has not asked yet (HSUSBD_CTL_IN_TOKEN), or the last packet is not sent.
 * Caller: wait for HSUSBD_CTL_SENT before the next packet and before HSUSBD_ControlStatus. */
/* Level: PARAM[F,r] STATE[F,r] WOULD_BLOCK[r] */
SPL_Status HSUSBD_ControlWrite(const uint8_t *data, uint32_t length);

/* Next packet of an OUT data stage.
 * PARAM: a pointer is NULL (FULL); size below 64.
 * STATE: the module clock is off (FULL); not initialised; a new setup packet waits.
 * WOULD_BLOCK: no packet.
 * HW: the controller reports more than 64 bytes; the buffer is emptied.
 * Caller: none */
/* Level: PARAM[F,r] STATE[F,r] HW[r] WOULD_BLOCK[r] */
SPL_Status HSUSBD_ControlRead(uint8_t *buffer, uint32_t size, uint32_t *length);

/* Lets the controller answer the status stage; HSUSBD_CTL_STATUS_DONE follows.
 * STATE: the module clock is off (FULL); not initialised; a new setup packet waits.
 * WOULD_BLOCK: a zero-length packet of the data stage is not sent.
 * Caller: the request has been carried out. */
/* Level: STATE[F,r] WOULD_BLOCK[r] */
SPL_Status HSUSBD_ControlStatus(void);

/* Refuses the request: STALL until the next setup packet.
 * STATE: the module clock is off (FULL); not initialised; a new setup packet waits.
 * Caller: when HSUSBD_CTL_RECEIVED comes afterwards, call it again: a data packet that was on its
 * way would otherwise keep the host waiting. */
/* Level: STATE[F,r] */
SPL_Status HSUSBD_ControlStall(void);

/* Opens an endpoint: buffer empty, next packet DATA0, interrupts off.
 * PARAM: endpoint is NULL (FULL); a value outside its range; the buffer overlaps that of an open
 * endpoint.
 * STATE: the module clock is off (FULL); not initialised; the slot is open; the address is open in
 * another slot.
 * HW: the setting does not read back; buffer start, end and packet size are read back before the
 * slot is opened (EPCFG), so a lost one never opens it.
 * State on failure: PARAM and STATE write nothing. HW: the slot is closed.
 * Caller: none */
/* Level: PARAM[F,r] STATE[F,r] HW[r] */
SPL_Status HSUSBD_EndpointOpen(const HSUSBD_EndpointTypeDef *endpoint);

/* Closes an endpoint; its packet and its flags are dropped.
 * PARAM: slot above 11.
 * STATE: the module clock is off (FULL).
 * Caller: none */
/* Level: PARAM[r] STATE[F] */
SPL_Status HSUSBD_EndpointClose(uint32_t slot);

/* halt 1: STALL, a waiting IN packet is dropped. halt 0: normal, next packet DATA0.
 * PARAM: slot above 11; halt above 1.
 * STATE: the module clock is off (FULL); the slot is not open; not connected.
 * Caller: none */
/* Level: PARAM[r] STATE[F,r] */
SPL_Status HSUSBD_EndpointHalt(uint32_t slot, uint32_t halt);

/* Gives one IN packet to the controller, 0..packetSize bytes. HSUSBD_EPT_SENT follows.
 * PARAM: slot above 11; length above packetSize; data is NULL with a length (FULL).
 * STATE: the module clock is off (FULL); the slot is not an open IN endpoint, or it is halted;
 * not connected: the controller would lose the data.
 * WOULD_BLOCK: the last packet is not sent.
 * Caller: none */
/* Level: PARAM[F,r] STATE[F,r] WOULD_BLOCK[r] */
SPL_Status HSUSBD_EndpointWrite(uint32_t slot, const uint8_t *data, uint32_t length);

/* Takes one OUT packet; length 0 with SPL_OK is a zero-length packet.
 * PARAM: slot above 11; a pointer is NULL (FULL); size below packetSize.
 * STATE: the module clock is off (FULL); not initialised; the slot is not an open OUT endpoint.
 * WOULD_BLOCK: no packet.
 * HW: the controller reports more bytes than packetSize; the buffer is emptied.
 * Caller: after HSUSBD_EPT_RECEIVED repeat it until WOULD_BLOCK: the next packet may arrive during
 * the call and share the flag. */
/* Level: PARAM[F,r] STATE[F,r] HW[r] WOULD_BLOCK[r] */
SPL_Status HSUSBD_EndpointRead(uint32_t slot, uint8_t *buffer, uint32_t size, uint32_t *length);

#ifdef __cplusplus
}
#endif

#endif /* M460_HSUSBD_H */
