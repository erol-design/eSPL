#ifndef M460_CANFD_H
#define M460_CANFD_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* CAN FD driver, CANFD0..CANFD3 (TRM M463/M467 Rev 1.03 section 6.38,
 * Docs/v0.1_CANFD_CONTRACT.md). The instance list is that of the M467 parts (default part
 * M467KJHAN, bench part M467HJHAN: 4 units each, TRM 3.3.2); a part with fewer
 * CAN FD units (M463KGCAE: 2) is not profiled in v0.1 (external review M460-017, WORK_QUEUE
 * Q-017): do not pass an instance the part does not have.
 *
 * Bring-up: CLK_KernelClockConfig(CLK_KERNEL_CANFDn, crystal source) and module clock, pins, then
 *   CANFD_StructInit -> CANFD_CalcTiming -> CANFD_Init (poll while SPL_BUSY) -> CANFD_SetFilter
 *   -> CANFD_Start (poll)
 * The message RAM (1 KB per instance) is divided by the driver from the element counts of the
 * configuration; messages go out through one transmit FIFO and come in through two receive FIFOs.
 * Not in v0.1: dedicated receive / transmit buffers, transmit queue, transmit event FIFO, high
 * priority filters, second interrupt line, time-out counter, external time stamp.
 *
 * The kernel clock must come from the crystal: HXT, or PLL / 2 while the PLL runs from HXT. The
 * reset value of the clock selector is the RC oscillator, whose tolerance is too wide for CAN:
 * CANFD_Init refuses it at every level, also a PLL that was restarted from HIRC after
 * CLK_KernelClockConfig (it reads the selector and CLK_PLLCTL.PLLSRC).
 *
 * Bus-off: the controller stops (CANFD_ReadErrorState), nothing recovers by itself.
 * CANFD_AbortTransmit, then CANFD_Start rejoins the bus; or CANFD_Init starts from scratch.
 *
 * Check level: instance, NULL and module clock checks are FULL only. Configuration, message and
 * filter contents, flag masks and the controller state are checked at every level.
 *
 * Receive filter: with CANFD_NO_MATCH_* other than reject, frames that no filter matches are
 * stored too (message->matched = 0); dropping unwanted ids is then the caller's duty.
 * Error state: the driver does not watch the bus. The caller reads CANFD_ReadErrorState (or
 * enables the error flags) periodically and acts on error passive and bus-off.
 * Polling: every BUSY answer (CANFD_Init, CANFD_Start, CANFD_Stop, CANFD_Transmit) needs a bound
 * set by the caller; the driver never waits.
 *
 * Concurrency: CANFD_Transmit uses the put index, CANFD_Receive the get index of its FIFO: one
 * context per direction and FIFO. CANFD_ReadErrorState has read side effects: one context. */

#define CANFD_RAM_WORDS 256U
#define CANFD_STD_FILTERS_MAX 128U
#define CANFD_EXT_FILTERS_MAX 64U
#define CANFD_RX_ELEMENTS_MAX 64U
#define CANFD_TX_ELEMENTS_MAX 32U
#define CANFD_DATA_MAX 64U
#define CANFD_STD_ID_MAX 0x7FFU
#define CANFD_EXT_ID_MAX 0x1FFFFFFFU

/* Bus connection. INTERNAL: no pin is used, the controller receives its own frames. EXTERNAL: the
 * same, but the frames also leave on TXD. MONITOR: receives, never drives the bus. */
#define CANFD_MODE_NORMAL 0U
#define CANFD_MODE_MONITOR 1U
#define CANFD_MODE_LOOPBACK_INTERNAL 2U
#define CANFD_MODE_LOOPBACK_EXTERNAL 3U

/* Where frames go that match no filter. */
#define CANFD_NO_MATCH_FIFO0 0U
#define CANFD_NO_MATCH_FIFO1 1U
#define CANFD_NO_MATCH_REJECT 2U

#define CANFD_PHASE_NOMINAL 0U
#define CANFD_PHASE_DATA 1U

#define CANFD_FILTER_RANGE 0U      /* id1 <= id <= id2 */
#define CANFD_FILTER_DUAL 1U       /* id1 or id2 */
#define CANFD_FILTER_MASK 2U       /* (id & id2) == (id1 & id2) */
#define CANFD_FILTER_TO_NOTHING 0U /* filter element off */
#define CANFD_FILTER_TO_FIFO0 1U
#define CANFD_FILTER_TO_FIFO1 2U
#define CANFD_FILTER_REJECT 3U

/* Flags of CANFD_ReadFlags (CANFD_IR bits); each is also an interrupt source. */
#define CANFD_FLAG_RX0_NEW CANFD_IR_RF0N_Msk
#define CANFD_FLAG_RX0_FULL CANFD_IR_RF0F_Msk
#define CANFD_FLAG_RX0_LOST CANFD_IR_RF0L_Msk
#define CANFD_FLAG_RX1_NEW CANFD_IR_RF1N_Msk
#define CANFD_FLAG_RX1_FULL CANFD_IR_RF1F_Msk
#define CANFD_FLAG_RX1_LOST CANFD_IR_RF1L_Msk
#define CANFD_FLAG_TX_DONE CANFD_IR_TC_Msk        /* a frame was sent */
#define CANFD_FLAG_TX_CANCELLED CANFD_IR_TCF_Msk  /* a cancellation is finished */
#define CANFD_FLAG_TX_EMPTY CANFD_IR_TFE_Msk      /* transmit FIFO empty */
#define CANFD_FLAG_TIME_WRAP CANFD_IR_TSW_Msk     /* time stamp counter wrapped */
#define CANFD_FLAG_RAM_LATE CANFD_IR_MRAF_Msk     /* message RAM not served in time */
#define CANFD_FLAG_PASSIVE CANFD_IR_EP_Msk        /* error passive state changed */
#define CANFD_FLAG_WARNING CANFD_IR_EW_Msk        /* warning state changed */
#define CANFD_FLAG_BUS_OFF CANFD_IR_BO_Msk        /* bus-off state changed */
#define CANFD_FLAG_ERROR_NOMINAL CANFD_IR_PEA_Msk /* protocol error, arbitration phase */
#define CANFD_FLAG_ERROR_DATA CANFD_IR_PED_Msk    /* protocol error, data phase */
#define CANFD_FLAGS_ALL                                                                            \
    (CANFD_FLAG_RX0_NEW | CANFD_FLAG_RX0_FULL | CANFD_FLAG_RX0_LOST | CANFD_FLAG_RX1_NEW |         \
     CANFD_FLAG_RX1_FULL | CANFD_FLAG_RX1_LOST | CANFD_FLAG_TX_DONE | CANFD_FLAG_TX_CANCELLED |    \
     CANFD_FLAG_TX_EMPTY | CANFD_FLAG_TIME_WRAP | CANFD_FLAG_RAM_LATE | CANFD_FLAG_PASSIVE |       \
     CANFD_FLAG_WARNING | CANFD_FLAG_BUS_OFF | CANFD_FLAG_ERROR_NOMINAL | CANFD_FLAG_ERROR_DATA)

/* Bit time = (1 + segment1 + segment2) time quanta; quantum = prescaler kernel clocks; the sample
 * point lies after segment1. All values are the real ones, not register values. */
typedef struct
{
    uint32_t prescaler; /* 1..512, data phase 1..32 */
    uint32_t segment1;  /* 2..256, data phase 1..32 */
    uint32_t segment2;  /* 2..128, data phase 1..16 */
    uint32_t jumpWidth; /* 1..segment2 */
} CANFD_TimingTypeDef;

typedef struct
{
    CANFD_TimingTypeDef nominal;
    CANFD_TimingTypeDef data;   /* used with bitRateSwitch */
    uint8_t mode;               /* CANFD_MODE_* */
    uint8_t fdEnable;           /* 1: FD frames allowed */
    uint8_t bitRateSwitch;      /* 1: data phase with the data timing; needs fdEnable */
    uint8_t delayCompensation;  /* 1: transmitter delay compensation; needs bitRateSwitch and
                                 * a data prescaler of 1 or 2 (TRM DBTP.DBRP) */
    uint8_t autoRetransmit;     /* 1: repeat after error or lost arbitration */
    uint8_t dataBytes;          /* data room per element: 8 12 16 20 24 32 48 64 */
    uint8_t standardFilters;    /* filter elements for 11-bit ids, 0..128 */
    uint8_t extendedFilters;    /* filter elements for 29-bit ids, 0..64 */
    uint8_t rxFifo0;            /* elements, 0..64 */
    uint8_t rxFifo1;            /* elements, 0..64 */
    uint8_t txFifo;             /* elements, 1..32 */
    uint8_t noMatch;            /* CANFD_NO_MATCH_* */
    uint8_t rejectRemote;       /* 1: remote frames are dropped before the filters */
    uint8_t timeStampPrescaler; /* 0: no time stamps; 1..16 nominal bit times per count */
    uint32_t interrupts;        /* CANFD_FLAG_* that raise the interrupt (line 0) */
} CANFD_InitTypeDef;

typedef struct
{
    uint32_t id1;
    uint32_t id2;
    uint8_t extended; /* 1: 29-bit ids */
    uint8_t kind;     /* CANFD_FILTER_RANGE / DUAL / MASK */
    uint8_t target;   /* CANFD_FILTER_TO_* or CANFD_FILTER_REJECT */
} CANFD_FilterTypeDef;

typedef struct
{
    uint32_t id;
    uint8_t extended;      /* 1: 29-bit id */
    uint8_t remote;        /* 1: remote frame, no data */
    uint8_t fd;            /* 1: FD frame */
    uint8_t bitRateSwitch; /* 1: data phase with the data timing */
    uint8_t length;        /* bytes: 0..8, FD also 12 16 20 24 32 48 64 */
    uint8_t errorPassive;  /* receive only: the sender was error passive */
    uint8_t truncated;     /* receive only: frame had more data than dataBytes */
    uint8_t matched;       /* receive only: 1 a filter matched */
    uint8_t filterIndex;   /* receive only: which one, when matched */
    uint16_t timeStamp;    /* receive only: counter at start of frame */
    uint8_t data[CANFD_DATA_MAX];
} CANFD_MessageTypeDef;

typedef struct
{
    uint8_t busOff; /* 1: not on the bus */
    uint8_t errorPassive;
    uint8_t warning;        /* an error counter reached 96 */
    uint8_t lastError;      /* PSR.LEC: 0 none .. 6 CRC, 7 nothing happened since the last read */
    uint8_t lastDataError;  /* PSR.DLEC, same coding, data phase */
    uint8_t transmitErrors; /* counter, 0..255 */
    uint8_t receiveErrors;  /* counter, 0..127 */
    uint8_t delayMeasured;  /* PSR.TDCV, kernel clocks */
} CANFD_ErrorStateTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* Fills cfg: normal mode, classic CAN, automatic retransmission, 8 data bytes, no filter element,
 * FIFO 0 with 8 and transmit FIFO with 8 elements, everything received into FIFO 0, remote frames
 * kept, no time stamp, no interrupt. The timings are 0 and must be set.
 * PARAM: cfg is NULL.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status CANFD_StructInit(CANFD_InitTypeDef *cfg);

/* Calculates a timing that gives exactly bitRate (4..385 quanta, every prescaler that divides).
 * Priority: first the sample point nearest to samplePermille that the segment limits of the phase
 * allow (it may be clamped: segment2 at least 2 nominal, 1 data), then the smallest prescaler among
 * equal distances. Jump width: data phase segment2; nominal phase segment2 - 1 (TRM CANFD_NBTP:
 * NSJW should be smaller than NTSEG2). No register access.
 * PARAM: timing is NULL (FULL); phase is not CANFD_PHASE_*; bitRate is 0; samplePermille is not
 * 500..900; no exact solution exists (then *timing is not changed).
 * Caller: both ends of the bus need the same sample point as nearly as possible. */
/* Level: PARAM[F,r] */
SPL_Status CANFD_CalcTiming(uint32_t clockHz, uint32_t bitRate, uint32_t samplePermille,
                            uint32_t phase, CANFD_TimingTypeDef *timing);

/* Takes the controller off the bus at once (a frame being received is cut) and writes the whole
 * configuration; all filter elements are off, all flags cleared, all FIFOs empty.
 * PARAM: canfd is not CANFD0..CANFD3, cfg is NULL (FULL); a value is not allowed; the elements need
 * more than the 1 KB message RAM; noMatch routes into a FIFO with 0 elements (transmit only: both
 * FIFOs 0 and CANFD_NO_MATCH_REJECT).
 * STATE: the module clock is off (FULL); the kernel clock source is not the crystal path;
 * frames are still requested while the controller is on the bus (CANFD_Stop or CANFD_AbortTransmit
 * first; not asked when stopped, bus-off or in restricted operation, where they are dropped).
 * BUSY: the controller has not entered the initialisation mode yet; call again.
 * HW: a register does not read back: control, bit timings, or the message RAM layout (filter
 * lists, FIFO starts and sizes, element sizes); the mark of a good configuration is set last.
 * State on failure: PARAM and STATE write nothing; BUSY only CCCR.INIT. HW: off the bus, interrupts
 * off; CANFD_SetFilter, CANFD_Start and CANFD_Transmit answer STATE until CANFD_Init succeeds.
 * Caller: the kernel clock is at most HCLK; bound the polling. */
/* Level: PARAM[F,r] STATE[r] HW[r] BUSY[r] */
SPL_Status CANFD_Init(CANFD_T *canfd, const CANFD_InitTypeDef *cfg);

/* Writes one filter element, effective with the next CANFD_Start.
 * PARAM: canfd is not CANFD0..CANFD3, filter is NULL (FULL); index outside the configured list, id
 * too large, kind or target unknown; target is a FIFO with 0 elements (its frames would be lost
 * without a flag).
 * STATE: the module clock is off (FULL); the controller is not stopped; no good CANFD_Init.
 * State on failure: nothing written.
 * Caller: the first matching element decides: order them. */
/* Level: PARAM[F,r] STATE[r] */
SPL_Status CANFD_SetFilter(CANFD_T *canfd, uint32_t index, const CANFD_FilterTypeDef *filter);

/* Joins the bus (after CANFD_Init, CANFD_Stop or bus-off). The node takes part after 11 recessive
 * bits, after bus-off after 129 times 11.
 * PARAM: canfd is not CANFD0..CANFD3.
 * STATE: the module clock is off (FULL); no good CANFD_Init.
 * BUSY: still in initialisation mode; call again.
 * Caller: bound the polling. Frames still requested from before bus-off are sent now: use
 * CANFD_AbortTransmit first when they are out of date. */
/* Level: STATE[r] BUSY[r] */
SPL_Status CANFD_Start(CANFD_T *canfd);

/* Leaves the bus after the requested frames are sent and the bus is idle.
 * PARAM: canfd is not CANFD0..CANFD3.
 * STATE: the module clock is off.
 * BUSY: not finished; call again.
 * The stop request is a read-modify-write of CANFD_CCCR: when bus-off sets INIT between the read
 * and the write, INIT is written to 1 again (a stale 0 would start the bus-off recovery).
 * Caller: bound the polling: without a partner that acknowledges it never ends (CANFD_AbortTransmit
 * first). */
/* Level: BUSY[r] */
SPL_Status CANFD_Stop(CANFD_T *canfd);

/* Puts one frame into the transmit FIFO and requests its transmission. Only data[0..length-1] is
 * read; the rest of the last RAM word is 0. A remote frame reads no data.
 * PARAM: canfd is not CANFD0..CANFD3, message is NULL (FULL); id too large; length is not a length
 * CAN can carry or does not fit dataBytes; remote with fd; fd or bitRateSwitch not enabled by the
 * configuration.
 * STATE: the module clock is off (FULL); no successful CANFD_Init; the controller is stopped,
 * bus-off, in CANFD_MODE_MONITOR, or CANFD_Stop was called and has not finished; or, after
 * CANFD_FLAG_RAM_LATE, in restricted operation (only CANFD_Init ends that). Asked before the frame
 * is looked at.
 * BUSY: FIFO full; nothing written.
 * Caller: SPL_OK means requested, not sent: CANFD_FLAG_TX_DONE or CANFD_GetTxPending. Not between a
 * CANFD_Init that answered BUSY and its repetition: that window is not visible in the chip and the
 * frame would be dropped. */
/* Level: PARAM[F,r] STATE[r] BUSY[r] */
SPL_Status CANFD_Transmit(CANFD_T *canfd, const CANFD_MessageTypeDef *message);

/* Requests the cancellation of every pending frame. A frame on the bus is finished or fails first.
 * PARAM: canfd is not CANFD0..CANFD3.
 * STATE: the module clock is off (FULL); in configuration mode after CANFD_Init.
 * Caller: finished when CANFD_GetTxPending gives 0. */
/* Level: STATE[r] */
SPL_Status CANFD_AbortTransmit(CANFD_T *canfd);

/* *pending = bit per transmit FIFO element whose request is still open.
 * PARAM: canfd is not CANFD0..CANFD3, pending is NULL (FULL).
 * STATE: the module clock is off (FULL).
 * Caller: a cleared bit is not "sent": with autoRetransmit = 0 a frame that lost arbitration or
 * met an error clears its request too (TRM TXBRP, DAR). Sent = CANFD_FLAG_TX_DONE (TXBTO); a
 * frame that ended without it was not sent (TXBCF). */
/* Level: PARAM[F] */
SPL_Status CANFD_GetTxPending(CANFD_T *canfd, uint32_t *pending);

/* Takes the oldest frame out of receive FIFO 0 or 1.
 * PARAM: canfd is not CANFD0..CANFD3, message is NULL (FULL); fifo is above 1.
 * STATE: the module clock is off.
 * BUSY: FIFO empty; *message not changed.
 * Caller: bytes of message->data from message->length on are not changed. Lost frames show in
 * CANFD_FLAG_RXn_LOST. */
/* Level: PARAM[F,r] BUSY[r] */
SPL_Status CANFD_Receive(CANFD_T *canfd, uint32_t fifo, CANFD_MessageTypeDef *message);

/* *flags = CANFD_FLAG_* bits. No side effect.
 * PARAM: canfd is not CANFD0..CANFD3, flags is NULL.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status CANFD_ReadFlags(CANFD_T *canfd, uint32_t *flags);

/* Clears flags; others are not touched.
 * PARAM: canfd is not CANFD0..CANFD3, flags is empty or has undefined bits.
 * STATE: the module clock is off.
 * Caller: clear RXn_NEW before emptying the FIFO, not after it. */
/* Level: PARAM[r] */
SPL_Status CANFD_ClearFlags(CANFD_T *canfd, uint32_t flags);

/* Reads state and error counters. Side effect of the chip: the last error codes restart at 7.
 * PARAM: canfd is not CANFD0..CANFD3, state is NULL.
 * STATE: the module clock is off.
 * Caller: one reader only. */
/* Level: PARAM[F] */
SPL_Status CANFD_ReadErrorState(CANFD_T *canfd, CANFD_ErrorStateTypeDef *state);

#ifdef __cplusplus
}
#endif

#endif /* M460_CANFD_H */
