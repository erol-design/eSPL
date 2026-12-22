#ifndef M460_EMAC_H
#define M460_EMAC_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* EMAC driver: Ethernet MAC with RMII, DMA rings, MDIO, IEEE 1588 time and PPS output (TRM
 * M463/M467 Rev 1.03 section 6.24, Docs/v0.1_EMAC_CONTRACT.md).
 *
 * The unit is a Synopsys DWC MAC 10/100 version 3.7. emac_reg.h of the vendor describes another
 * one: this header brings its own register map, EMAC0_REGS. EMAC_T must not be used.
 *
 * Pins (SYS_SetPinFunction, high slew rate): RMII REFCLK, CRSDV, RXD0, RXD1, RXERR, TXEN, TXD0,
 * TXD1 and MDC, MDIO; EMAC0_PPS for the pulse output. On the NuMaker-M467HJ board they are PA6,
 * PA7, PC6..PC8, PE8..PE12, and PB6 for PPS (Examples/M460_HwTest/hw_emac.c).
 * Bring-up: the pins above, HCLK of 25 MHz or more, CLK_PERIPH_EMAC0 clock,
 * SYS_ResetPeripheral, PHY out of reset with its 50 MHz REF_CLK running. Then EMAC_Reset and
 * EMAC_Init (call again while BUSY), PHY set-up over MDIO (check its identifier,
 * wait for the end of its reset), EMAC_SetLink with what it negotiated, EMAC_Start.
 * Link lost or changed: EMAC_Stop until it is not BUSY, EMAC_SetLink, EMAC_Start.
 * Memory: the rings and the receive buffers belong to the driver and the DMA from EMAC_Init until
 * EMAC_Abort has ended, also while stopped: the caller does not write them. EMAC_Stop rebuilds
 * both rings from the EMAC_Init addresses for the next EMAC_Start. A transmit frame buffer is the
 * caller's again when it is reclaimed or when EMAC_Stop returns SPL_OK.
 * Fatal bus error (EMAC_FLAG_BUS_ERROR) or a stop that does not end: EMAC_Abort, EMAC_Reset,
 * EMAC_Init. The driver does not recover by itself.
 *
 * One frame uses one descriptor and one buffer, without copy. The MAC adds the CRC and pads
 * short frames. One handle belongs to one context: calls are not reentrant.
 * Not in v0.1: checksum offload, frames in several buffers, exchange of receive buffers, VLAN,
 * flow control, wake-up, energy efficient mode, counters of the MAC, half duplex tuning.
 *
 * No function polls the hardware. The only wait is a fixed delay of at least 2 microseconds
 * (hclkHz / 500000 passes of a NOP loop, about 4 us at armclang -O2) before a write to a register
 * of the MAC clock domain that may repeat a write (D-EMAC-3): EMAC_Stop 4 times, EMAC_Start 3
 * times, the other functions that write those registers once (README.md, wait table).
 *
 * Check level: NULL and module clock checks are FULL only. Values, addresses and the state are
 * checked at every level. */

/* Register map (TRM 6.24 register map, HW-039). */
typedef struct
{
    volatile uint32_t MACCR;        /* 0x0000 MAC configuration */
    volatile uint32_t MACFFR;       /* 0x0004 frame filter */
    volatile uint32_t HASH[2];      /* 0x0008 */
    volatile uint32_t MIIADDR;      /* 0x0010 MDIO address and command */
    volatile uint32_t MIIDATA;      /* 0x0014 MDIO data */
    volatile uint32_t FLOWCR;       /* 0x0018 */
    volatile uint32_t VLANTAG;      /* 0x001C */
    volatile const uint32_t VER;    /* 0x0020 version, 0x1037 */
    volatile const uint32_t DBG;    /* 0x0024 state of FIFOs and protocol engines */
    uint32_t RESERVED0[4];          /* 0x0028 */
    volatile const uint32_t MACISR; /* 0x0038 */
    volatile uint32_t MACIMR;       /* 0x003C interrupt mask, 1 = masked */
    volatile uint32_t ADDR0H;       /* 0x0040 */
    volatile uint32_t ADDR0L;       /* 0x0044 */
    uint32_t RESERVED1[430];        /* 0x0048 */
    volatile uint32_t TSCTRL;       /* 0x0700 time stamp control */
    volatile uint32_t SSINC;        /* 0x0704 nanoseconds per step */
    volatile const uint32_t TIMES;  /* 0x0708 seconds */
    volatile const uint32_t TIMEN;  /* 0x070C nanoseconds */
    volatile uint32_t TIMESU;       /* 0x0710 seconds to load or add */
    volatile uint32_t TIMENU;       /* 0x0714 nanoseconds to load, add or subtract */
    volatile uint32_t ADDEND;       /* 0x0718 rate */
    volatile uint32_t TARGETS;      /* 0x071C */
    volatile uint32_t TARGETN;      /* 0x0720 */
    uint32_t RESERVED2[2];          /* 0x0724 */
    volatile uint32_t PPSCTRL;      /* 0x072C */
    uint32_t RESERVED3[12];         /* 0x0730 */
    volatile uint32_t PPSINT;       /* 0x0760 */
    volatile uint32_t PPSWIDTH;     /* 0x0764 */
    uint32_t RESERVED4[550];        /* 0x0768 */
    volatile uint32_t BUSMODE;      /* 0x1000 */
    volatile uint32_t TXPOLL;       /* 0x1004 */
    volatile uint32_t RXPOLL;       /* 0x1008 */
    volatile uint32_t RXLIST;       /* 0x100C */
    volatile uint32_t TXLIST;       /* 0x1010 */
    volatile uint32_t DMASTS;       /* 0x1014 flags, write 1 to clear */
    volatile uint32_t OPMODE;       /* 0x1018 */
    volatile uint32_t DMAIEN;       /* 0x101C interrupt enable */
    volatile const uint32_t MISSED; /* 0x1020 lost frames, a read clears */
} EMAC_RegistersTypeDef;

#define EMAC0_REGS ((EMAC_RegistersTypeDef *)EMAC_BASE)

/* DMA descriptor, 32 bytes. Rings are arrays of it in SRAM, 4-byte aligned. Private contents. */
typedef struct
{
    volatile uint32_t word[8];
} EMAC_Descriptor;

/* Receive filter. 0: frames to the own address and broadcasts. */
#define EMAC_FILTER_ALL 0x01U          /* every frame */
#define EMAC_FILTER_MULTICAST 0x10U    /* also every multicast frame */
#define EMAC_FILTER_NO_BROADCAST 0x20U /* broadcasts are rejected */

/* Options of EMAC_TxSubmit. */
#define EMAC_TX_TIMESTAMP 0x02000000U /* EMAC_TxReclaim reports the time of sending */

/* Flags and interrupt sources. */
#define EMAC_FLAG_TX 0x00000001U         /* a frame was sent */
#define EMAC_FLAG_TX_STOPPED 0x00000002U /* transmit process stopped */
#define EMAC_FLAG_TX_EMPTY 0x00000004U   /* nothing more to send (normal after every burst) */
#define EMAC_FLAG_TX_JABBER 0x00000008U
#define EMAC_FLAG_RX_OVERFLOW 0x00000010U  /* receive FIFO overflow, frame lost */
#define EMAC_FLAG_TX_UNDERFLOW 0x00000020U /* transmit process suspended until the next start */
#define EMAC_FLAG_RX 0x00000040U           /* a frame was received */
#define EMAC_FLAG_RX_NO_BUFFER 0x00000080U /* ring full, frames are lost */
#define EMAC_FLAG_RX_STOPPED 0x00000100U
#define EMAC_FLAG_RX_WATCHDOG 0x00000200U
#define EMAC_FLAG_BUS_ERROR 0x00002000U /* fatal: EMAC_Abort, EMAC_Reset, EMAC_Init */
#define EMAC_FLAGS_ALL 0x000023FFU

/* Frame status of EMAC_TxReclaim (TDES0) and EMAC_RxPoll (RDES0), the usual bits. */
#define EMAC_TXS_ERROR 0x00008000U
#define EMAC_TXS_NO_CARRIER 0x00000400U
#define EMAC_TXS_UNDERFLOW 0x00000002U
#define EMAC_RXS_TRUNCATED 0x00004000U
#define EMAC_RXS_ERROR 0x00008000U
#define EMAC_RXS_CRC_ERROR 0x00000002U

#define EMAC_FRAME_MIN 14U         /* two addresses and the type */
#define EMAC_FRAME_MAX 1514U       /* without CRC */
#define EMAC_RING_MAX 1024U        /* descriptors, at least 2 */
#define EMAC_TX_RING_MIN 3U        /* the transmit DMA fetches ahead (OSF, TRM p. 1265) */
#define EMAC_RX_BUFFER_MIN 1524U   /* a whole frame with CRC and VLAN tag */
#define EMAC_RX_BUFFER_MAX 8188U   /* multiple of 4 */
#define EMAC_HCLK_MIN_HZ 25000000U /* 100 Mbit/s needs the bus clock at the MII clock */
#define EMAC_HCLK_MAX_HZ 200000000U
#define EMAC_RATE_MAX_PPB 500000 /* 500 ppm */

typedef struct
{
    uint8_t address[6];      /* own MAC address, address[0] first on the wire, not multicast */
    uint32_t filter;         /* EMAC_FILTER_* */
    uint32_t hclkHz;         /* HCLK: MDIO clock, delay, rate of the 1588 clock */
    EMAC_Descriptor *txRing; /* in SRAM */
    uint32_t txCount;        /* 3..1024, all of them can be in flight */
    EMAC_Descriptor *rxRing; /* in SRAM */
    uint32_t rxCount;        /* 2..1024 */
    uint8_t *rxBuffers;      /* rxCount buffers one after the other, in SRAM, 4-byte aligned */
    uint32_t rxBufferSize;   /* of one buffer, EMAC_RX_BUFFER_MIN..MAX, multiple of 4 */
} EMAC_InitTypeDef;

/* Driver state in the memory of the caller, private. Set it to 0 once before the first call. */
typedef struct
{
    uint32_t state;
    uint32_t delay;
    uint32_t mdc;
    uint32_t hclkHz;
    EMAC_Descriptor *txRing;
    uint32_t txCount;
    uint32_t txHead;
    uint32_t txTail;
    uint32_t txUsed;
    uint32_t txRefused;
    EMAC_Descriptor *rxRing;
    uint32_t rxCount;
    uint32_t rxNext;
    uint32_t rxHeld;
    uint8_t *rxBuffers;
    uint32_t rxBufferSize;
    uint32_t timeStep;
    uint32_t timeAddend;
    uint32_t ppsOn;
    uint32_t ppsStart;
} EMAC_HandleTypeDef;

typedef struct
{
    const uint8_t *data; /* the buffer given to EMAC_TxSubmit, free again */
    uint32_t status;     /* EMAC_TXS_* */
    uint32_t seconds;    /* time of sending, valid with timeValid = 1 */
    uint32_t nanoseconds;
    uint8_t timeValid;
} EMAC_TxFrameTypeDef;

typedef struct
{
    uint8_t *data;    /* buffer of the driver, until EMAC_RxRelease */
    uint32_t length;  /* without CRC; 0 for a bad frame */
    uint32_t status;  /* EMAC_RXS_* */
    uint32_t seconds; /* time of reception, valid with timeValid = 1 */
    uint32_t nanoseconds;
    uint8_t timeValid;
} EMAC_RxFrameTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* Starts the software reset of MAC and DMA, the first step of every bring-up. The handle is
 * invalid until EMAC_Init.
 * PARAM: handle is NULL (FULL).
 * STATE: the module clock is off or the module reset is held (FULL); MAC or DMA is on.
 * BUSY: the unit does not answer yet after SYS_ResetPeripheral, or a reset runs: call again.
 * State on failure: nothing written, handle unchanged.
 * Caller: REF_CLK runs, else EMAC_Init stays BUSY: bound the number of calls. When the bound is
 * reached (no REF_CLK, a stop that never ends), the safe state is the module held in reset:
 * SYS_ResetPeripheral(SYS_RESET_EMAC0) with the PHY clock checked before the next try. */
/* Level: PARAM[F] STATE[F,r] BUSY[r] */
SPL_Status EMAC_Reset(EMAC_HandleTypeDef *handle);

/* No ring, no address, no clock value, filter 0, rxBufferSize 1524.
 * PARAM: config is NULL (FULL).
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status EMAC_StructInit(EMAC_InitTypeDef *config);

/* Second step: bus, rings, address, filter. The link is 10 Mbit/s half duplex until EMAC_SetLink,
 * all interrupts are off, the 1588 clock is off.
 * PARAM: a pointer is NULL (FULL); address is 0 or multicast; unknown filter bits; hclkHz outside
 * 25..200 MHz; a count outside 2..1024 (transmit 3..1024); a buffer size that is not allowed; a
 * ring or the buffers not 4-byte aligned or not inside SRAM; the TX ring, the RX ring and the
 * buffers share a byte (blocks that only touch are allowed). STATE: the module clock is off (FULL);
 * EMAC_Reset was not called before. BUSY: the reset has not ended: call again. HW: the bus setting
 * does not read back. State on failure: PARAM, STATE and BUSY write nothing. HW: every function
 * with this handle except EMAC_Reset and EMAC_Init answers STATE, and so does EMAC_SetInterrupts
 * with a mask; EMAC_SetInterrupts(0) works: it only switches off. EMAC_Init itself answers STATE
 * when the bus register took a part of the value: go on with EMAC_Reset. Caller: rings and buffers
 * belong to the driver from here until EMAC_Stop has returned SPL_OK, or, after EMAC_Abort, until
 * EMAC_Reset and EMAC_Init have ended the DMA. */
/* Level: PARAM[F,r] STATE[F,r] HW[r] BUSY[r] */
SPL_Status EMAC_Init(EMAC_HandleTypeDef *handle, const EMAC_InitTypeDef *config);

/* Speed 10 or 100 Mbit/s, fullDuplex 0 or 1, as the PHY negotiated them.
 * PARAM: handle is NULL (FULL); other values.
 * STATE: not initialised, or not stopped.
 * Caller: none */
/* Level: PARAM[F,r] STATE[r] */
SPL_Status EMAC_SetLink(const EMAC_HandleTypeDef *handle, uint32_t speedMbps, uint32_t fullDuplex);

/* Transmitter, both DMA processes, then the receiver on.
 * PARAM: handle is NULL (FULL).
 * STATE: not initialised, or not stopped.
 * Caller: EMAC_SetLink first. */
/* Level: PARAM[F] STATE[r] */
SPL_Status EMAC_Start(EMAC_HandleTypeDef *handle);

/* Stops in the order transmit DMA, MAC, receive DMA. Call it again while it returns BUSY; frames
 * may be reclaimed and polled in between. At SPL_OK the rings are empty: frames that were not
 * reclaimed or polled are dropped, their buffers belong to the caller, the flags are cleared, the
 * interrupt enables are kept.
 * PARAM: handle is NULL (FULL).
 * STATE: not running and not stopping; a frame of EMAC_RxPoll is held (EMAC_RxRelease first:
 * the stop would give its buffer back to the DMA while it is read). Nothing is written.
 * BUSY: a step has not ended.
 * Caller: bound the number of calls; a stop that does not end needs EMAC_Abort. */
/* Level: PARAM[F] STATE[r] BUSY[r] */
SPL_Status EMAC_Stop(EMAC_HandleTypeDef *handle);

/* Turns everything off at once, without order, for recovery. The handle becomes invalid; go on
 * with EMAC_Reset.
 * PARAM: handle is NULL (FULL).
 * STATE: not initialised.
 * Caller: no access to the buffers before EMAC_Reset and EMAC_Init have ended the DMA. */
/* Level: PARAM[F] STATE[r] */
SPL_Status EMAC_Abort(EMAC_HandleTypeDef *handle);

/* Starts reading a PHY register; EMAC_MdioResult gives the value about 30 microseconds later.
 * PARAM: handle is NULL (FULL); phy or index above 31.
 * STATE: not initialised.
 * BUSY: an MDIO access runs, nothing started.
 * Caller: one context uses MDIO. */
/* Level: PARAM[F,r] STATE[r] BUSY[r] */
SPL_Status EMAC_MdioRead(const EMAC_HandleTypeDef *handle, uint32_t phy, uint32_t index);

/* Starts writing a PHY register; EMAC_MdioResult tells the end.
 * PARAM: handle is NULL (FULL); phy or index above 31.
 * STATE: not initialised.
 * BUSY: an MDIO access runs, nothing started.
 * Caller: one context uses MDIO. */
/* Level: PARAM[F,r] STATE[r] BUSY[r] */
SPL_Status EMAC_MdioWrite(const EMAC_HandleTypeDef *handle, uint32_t phy, uint32_t index,
                          uint16_t value);

/* End of an MDIO access; value is the register read, or the value written.
 * PARAM: a pointer is NULL (FULL).
 * STATE: not initialised.
 * BUSY: the access runs.
 * Caller: 0xFFFF is also the answer of an address without PHY. */
/* Level: PARAM[F] STATE[r] BUSY[r] */
SPL_Status EMAC_MdioResult(const EMAC_HandleTypeDef *handle, uint16_t *value);

/* Queues a frame of length bytes without CRC. options: 0 or EMAC_TX_TIMESTAMP.
 * PARAM: a pointer is NULL (FULL); length outside 14..1514; data not inside SRAM; unknown options.
 * STATE: not running; a time stamp is wanted and the 1588 clock is off.
 * WOULD_BLOCK: the ring is full.
 * Caller: data stays unchanged until EMAC_TxReclaim returns it. */
/* Level: PARAM[F,r] STATE[r] WOULD_BLOCK[r] */
SPL_Status EMAC_TxSubmit(EMAC_HandleTypeDef *handle, const uint8_t *data, uint32_t length,
                         uint32_t options);

/* Returns the oldest sent frame.
 * PARAM: a pointer is NULL (FULL).
 * STATE: not running and not stopping.
 * WOULD_BLOCK: no frame has been sent since.
 * HW: the frame was not sent correctly (status); it is returned all the same.
 * Caller: none */
/* Level: PARAM[F] STATE[r] HW[r] WOULD_BLOCK[r] */
SPL_Status EMAC_TxReclaim(EMAC_HandleTypeDef *handle, EMAC_TxFrameTypeDef *frame);

/* Next received frame, without copy.
 * PARAM: a pointer is NULL (FULL).
 * STATE: not running and not stopping; the last frame was not released.
 * WOULD_BLOCK: no frame.
 * HW: a bad frame (CRC, too long, truncated), length 0; release it as well.
 * Caller: EMAC_RxRelease after SPL_OK and after HW. */
/* Level: PARAM[F] STATE[r] HW[r] WOULD_BLOCK[r] */
SPL_Status EMAC_RxPoll(EMAC_HandleTypeDef *handle, EMAC_RxFrameTypeDef *frame);

/* Gives the buffer of the last EMAC_RxPoll back to the receiver.
 * PARAM: handle is NULL (FULL).
 * STATE: no frame is held.
 * Caller: the buffer is not used any more. */
/* Level: PARAM[F] STATE[r] */
SPL_Status EMAC_RxRelease(EMAC_HandleTypeDef *handle);

/* Counts since the last call: received frames lost for want of a free buffer and by FIFO overflow,
 * and calls of EMAC_TxSubmit refused because the ring was full. A receive count that overflowed in
 * the unit reads as its maximum, 65535 and 2047.
 * PARAM: a pointer is NULL (FULL).
 * STATE: not initialised.
 * Caller: the read clears the counts; same context as EMAC_TxSubmit. */
/* Level: PARAM[F] STATE[r] */
SPL_Status EMAC_ReadLostFrames(EMAC_HandleTypeDef *handle, uint32_t *noBuffer, uint32_t *overflow,
                               uint32_t *txRefused);

/* EMAC_FLAG_* that are set.
 * PARAM: flags is NULL (FULL).
 * STATE: the module clock is off (FULL).
 * Caller: none */
/* Level: PARAM[F] STATE[F] */
SPL_Status EMAC_ReadFlags(uint32_t *flags);

/* Clears flags; 0 is allowed and clears nothing.
 * PARAM: flags has other bits than EMAC_FLAGS_ALL.
 * STATE: the module clock is off (FULL).
 * Caller: clear first, then empty the rings, else a frame in between gives no new interrupt. */
/* Level: PARAM[r] STATE[F] */
SPL_Status EMAC_ClearFlags(uint32_t flags);

/* Enables and disables sources of EMAC0_TXRX_IRQn. Its vector in the startup file of the vendor
 * has another name: EMAC0_IRQHandler; a handler EMAC0_TXRX_IRQHandler is never called. The mask
 * replaces the old one. Flags that are set give an interrupt at once.
 * PARAM: other bits than EMAC_FLAGS_ALL.
 * STATE: the module clock is off (FULL); sources is not 0 and there was no good EMAC_Init since the
 * last reset.
 * HW: the setting does not read back.
 * Caller: no sources after EMAC_Abort: it has no handle and is not refused there. */
/* Level: PARAM[r] STATE[F,r] HW[r] */
SPL_Status EMAC_SetInterrupts(uint32_t sources);

/* Receive filter, also while running.
 * PARAM: handle is NULL (FULL); unknown bits.
 * STATE: not initialised.
 * Caller: none */
/* Level: PARAM[F,r] STATE[r] */
SPL_Status EMAC_SetFilter(const EMAC_HandleTypeDef *handle, uint32_t filter);

/* Turns the 1588 clock on (reference HCLK, fine correction). From here on every received frame
 * carries its time. The clock has no valid time before EMAC_TimeSet.
 * PARAM: handle is NULL (FULL).
 * STATE: not initialised, or not stopped; already on.
 * Caller: HCLK does not change afterwards. */
/* Level: PARAM[F] STATE[r] */
SPL_Status EMAC_TimeEnable(EMAC_HandleTypeDef *handle);

/* Sets the time.
 * PARAM: handle is NULL (FULL); nanoseconds above 999999999.
 * STATE: the 1588 clock is off; the PPS output runs (its phase would be lost).
 * BUSY: the last change is being taken over.
 * Caller: none */
/* Level: PARAM[F,r] STATE[r] BUSY[r] */
SPL_Status EMAC_TimeSet(const EMAC_HandleTypeDef *handle, uint32_t seconds, uint32_t nanoseconds);

/* Adds nanoseconds, positive or negative, to the running time.
 * PARAM: handle is NULL (FULL); the amount is 1000000000 or more.
 * STATE: the 1588 clock is off; the PPS output runs.
 * BUSY: the last change is being taken over.
 * Caller: none */
/* Level: PARAM[F,r] STATE[r] BUSY[r] */
SPL_Status EMAC_TimeShift(const EMAC_HandleTypeDef *handle, int32_t nanoseconds);

/* Rate against HCLK in parts per 1000000000; replaces the last value, 0 is nominal. Allowed while
 * the PPS output runs, which follows.
 * PARAM: handle is NULL (FULL); outside +/- EMAC_RATE_MAX_PPB.
 * STATE: the 1588 clock is off.
 * BUSY: the last change is being taken over.
 * Caller: none */
/* Level: PARAM[F,r] STATE[r] BUSY[r] */
SPL_Status EMAC_TimeSetRate(const EMAC_HandleTypeDef *handle, int32_t partsPerBillion);

/* Time as a consistent pair.
 * PARAM: a pointer is NULL (FULL).
 * STATE: the 1588 clock is off.
 * Caller: an interrupt of more than one second inside the call gives a wrong pair. */
/* Level: PARAM[F] STATE[r] */
SPL_Status EMAC_TimeGet(const EMAC_HandleTypeDef *handle, uint32_t *seconds, uint32_t *nanoseconds);

/* One pulse per second on the EMAC0_PPS pin, the first at startSecond, widthNs long (rounded down
 * to the step of the clock, at most 80 ns).
 * PARAM: handle is NULL (FULL); widthNs below 100 or above 999999000.
 * STATE: the 1588 clock is off; the output runs; startSecond is less than 2.000000000 s ahead of
 * the present time (seconds and nanoseconds, read as a consistent pair), or in the past. BUSY: the
 * last command or target time is being taken over. Caller: pin function; EMAC_TimeSet has been
 * taken over. */
/* Level: PARAM[F,r] STATE[r] BUSY[r] */
SPL_Status EMAC_PpsStart(EMAC_HandleTypeDef *handle, uint32_t startSecond, uint32_t widthNs);

/* Stops the pulses at once.
 * PARAM: handle is NULL (FULL).
 * STATE: the output does not run.
 * BUSY: the last command is being taken over, or the first pulse is less than 2.000000000 s away
 * (full time) and a cancellation could come too late: call again.
 * Caller: none */
/* Level: PARAM[F] STATE[r] BUSY[r] */
SPL_Status EMAC_PpsStop(EMAC_HandleTypeDef *handle);

#ifdef __cplusplus
}
#endif

#endif /* M460_EMAC_H */
