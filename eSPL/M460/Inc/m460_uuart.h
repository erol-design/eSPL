#ifndef M460_UUART_H
#define M460_UUART_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* USCI0 as UART (TRM M463/M467 Rev 1.03 sections 6.19 and 6.20, Docs/v0.1_UUART_CONTRACT.md).
 *
 * One more asynchronous port on the universal serial interface: 6 to 13 data bits, parity, 1 or 2
 * stop bits, flow control by nCTS and nRTS, PDMA. Buffers: 1 word to send, 2 received words. The
 * same hardware is used by USPI and UI2C: only one protocol at a time, Init refuses while another
 * one is active. Not in v0.1: baud rate detection, 9-bit address mode, inverted lines, wake-up.
 *
 * No waits: UUART_TryWrite / UUART_TryRead return SPL_WOULD_BLOCK; the caller owns the time bound.
 *
 * Caller duties: module clock on (CLK_PERIPH_USCI0); pin functions: USCI0_DAT0 receives, USCI0_DAT1
 * sends, USCI0_CTL0 is nCTS, USCI0_CTL1 is nRTS; a pull-up on the receive pin when the other side
 * can be missing; NVIC and the handler USCI0_IRQHandler. A flag is set with its interrupt off too:
 * the handler looks only at the events it has enabled.
 *
 * Check level: values, baud rate, flag masks and "the UART protocol is active" at every level:
 * without it the registers belong to nobody or to another protocol, so reads and clears answer
 * STATE too. FULL only (caller duty at FAST): the instance, NULL pointers, module clock.
 *
 * Concurrency: one owner. One writer and one reader may be two contexts: they use different
 * registers. */

#define UUART_PARITY_OFF 0U
#define UUART_PARITY_ODD_BIT 1U
#define UUART_PARITY_EVEN_BIT 2U

/* Flow control: nCTS holds back the next frame, nRTS goes inactive (high) when both receive
 * buffers are full. */
#define UUART_FLOW_OFF 0U
#define UUART_FLOW_RTS (1U << 3)
#define UUART_FLOW_CTS (1U << 4)

/* Flags of UUART_ReadStatus. */
#define UUART_FLAG_TX_START (1U << 1) /* a word has moved to the shift register */
#define UUART_FLAG_TX_END (1U << 2)   /* last stop bit sent and nothing to follow */
#define UUART_FLAG_RX_START (1U << 3) /* a start bit was received */
#define UUART_FLAG_RX_END (1U << 4)   /* a word was received */
#define UUART_FLAG_PARITY_ERROR (1U << 5)
#define UUART_FLAG_FRAME_ERROR (1U << 6)
/* Data, parity and stop bit all 0. After a frame with a framing error the chip sometimes reports a
 * break as framing error only (HW-051): a word of 0 with UUART_FLAG_FRAME_ERROR is the safe sign.
 */
#define UUART_FLAG_BREAK (1U << 7)
#define UUART_FLAG_RX_BUSY (1U << 10)     /* level: a frame is being received */
#define UUART_FLAG_CTS_HIGH (1U << 17)    /* level of nCTS: 1 holds the transmitter back */
#define UUART_FLAG_RX_EMPTY (1U << 20)    /* level */
#define UUART_FLAG_RX_FULL (1U << 21)     /* level */
#define UUART_FLAG_RX_OVERFLOW (1U << 23) /* a received word was lost */
#define UUART_FLAG_TX_EMPTY (1U << 28)    /* level: the send buffer takes a word */
#define UUART_FLAG_TX_FULL (1U << 29)     /* level */

/* What UUART_ClearFlags accepts. */
#define UUART_FLAGS_CLEARABLE 0x008000FEU

/* Interrupts: the flags that can raise one. LINE_ERROR stands for parity, framing and break. */
#define UUART_EVENT_LINE_ERROR UUART_FLAG_PARITY_ERROR
#define UUART_EVENTS_ALL                                                                           \
    (UUART_FLAG_TX_START | UUART_FLAG_TX_END | UUART_FLAG_RX_START | UUART_FLAG_RX_END |           \
     UUART_EVENT_LINE_ERROR | UUART_FLAG_RX_OVERFLOW)

#define UUART_DMA_TX (1U << 1)
#define UUART_DMA_RX (1U << 2)

typedef struct
{
    uint32_t clockHz;     /* PCLK0, stated by the caller */
    uint32_t baud;        /* requested baud rate */
    uint32_t dataBits;    /* 6..13 */
    uint32_t parity;      /* UUART_PARITY_* */
    uint32_t stopBits;    /* 1 or 2 */
    uint32_t flowControl; /* UUART_FLOW_OFF or UUART_FLOW_RTS | UUART_FLOW_CTS */
    uint32_t interrupts;  /* events, 0 = none */
} UUART_InitTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* *cfg = 8 data bits, no parity, 1 stop bit, no flow control, no interrupt. clockHz and baud are 0:
 * the caller sets them, UUART_Init refuses a forgotten one.
 * PARAM: cfg is NULL.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status UUART_StructInit(UUART_InitTypeDef *cfg);

/* *actual = baud rate the divider really gives. Pure calculation, no register access.
 * PARAM: actual is NULL; clockHz or baud is 0; no divider (clockHz / 6 is the fastest rate,
 * clockHz / 131072 the slowest) comes within 1 % of the request. The error is taken against the
 * request; the divider with the nearest rate wins, as in UART_CalcBaud.
 * Caller: none */
/* Level: PARAM[F,r] */
SPL_Status UUART_CalcBaud(uint32_t clockHz, uint32_t baud, uint32_t *actual);

/* Takes USCI0 for the UART protocol and leaves it ready to send and receive.
 * Write order: protocol reset; baud rate; inputs; frame; both buffers emptied; PDMA off; protocol
 * enabled; read-back; flags cleared; interrupts. Every register of the protocol is written.
 * PARAM: uuart is not UUART0; cfg is NULL; a field is out of its range; the baud rate cannot be met
 * (UUART_CalcBaud).
 * STATE: module clock off (FULL); USCI0 is in use, by this or another protocol.
 * HW: a register does not read back as written.
 * State on failure: PARAM / STATE: nothing written. HW: USCI0 without a protocol, interrupts off;
 * every function but UUART_Init and UUART_Disable answers STATE at every level until UUART_Init
 * succeeds.
 * Recovery: STATE: UUART_Disable (or the Disable of the other protocol) first. HW: call again; a
 * second SPL_ERR_HW is a hardware fault.
 * Caller: clockHz true, pins configured. */
/* Level: PARAM[F,r] STATE[r] HW[r] */
SPL_Status UUART_Init(UUART_T *uuart, const UUART_InitTypeDef *cfg);

/* Interrupts off, PDMA requests off, protocol switched off. The transmit pin goes to its idle level
 * at once: a frame that is still moving out is cut.
 * PARAM: uuart is not UUART0.
 * STATE: module clock off (FULL); USCI0 runs another protocol: it is left alone.
 * State on failure: nothing written.
 * Caller: last frame sent (UUART_FLAG_TX_END, see UUART_TryWrite). */
/* Level: STATE[r] */
SPL_Status UUART_Disable(UUART_T *uuart);

/* Puts one word in the send buffer, right aligned; bits above dataBits are not sent.
 * PARAM: uuart is not UUART0.
 * STATE: module clock off (FULL); the UART protocol is not active.
 * WOULD_BLOCK: the buffer is full; nothing written.
 * Caller: the hardware has no "line is idle" level. To learn that the last frame has left (RS-485
 * direction, UUART_Disable): after the last word wait for UUART_FLAG_TX_EMPTY, clear
 * UUART_FLAG_TX_END within one frame time, then wait for UUART_FLAG_TX_END. Bound that wait: when
 * the clear comes later (an interrupt between), the flag of the last frame is gone for good. */
/* Level: STATE[r] WOULD_BLOCK[r] */
SPL_Status UUART_TryWrite(UUART_T *uuart, uint32_t data);

/* Takes the oldest received word.
 * PARAM: uuart is not UUART0; data is NULL.
 * STATE: module clock off (FULL); the UART protocol is not active.
 * HW: this word was received with a parity, framing or break error. The word has been taken,
 * *data holds its data bits.
 * WOULD_BLOCK: no word received; *data unchanged.
 * State on failure: PARAM / STATE: *data unchanged.
 * Recovery: HW: the protocol layer decides about the word; UUART_ReadStatus tells which error,
 * UUART_ClearFlags clears it.
 * Caller: a lost word (UUART_FLAG_RX_OVERFLOW) is not reported here: the words in the buffer are
 * good, the gap is behind them. */
/* Level: PARAM[F] STATE[r] HW[r] WOULD_BLOCK[r] */
SPL_Status UUART_TryRead(UUART_T *uuart, uint32_t *data);

/* *flags = UUART_FLAG_*, no side effect.
 * PARAM: uuart is not UUART0; flags is NULL.
 * STATE: module clock off (FULL); the UART protocol is not active.
 * Caller: none */
/* Level: PARAM[F] STATE[r] */
SPL_Status UUART_ReadStatus(UUART_T *uuart, uint32_t *flags);

/* Clears the given flags by direct writes of the mask, read back as barrier.
 * PARAM: uuart is not UUART0; flags is 0 or has a bit outside UUART_FLAGS_CLEARABLE.
 * STATE: module clock off (FULL); the UART protocol is not active.
 * Caller: clear only the flags that were read and handled. Clearing one of FRAME_ERROR,
 * PARITY_ERROR and BREAK clears all three (HW-064): read them before, clear them together. */
/* Level: PARAM[r] STATE[r] */
SPL_Status UUART_ClearFlags(UUART_T *uuart, uint32_t flags);

/* Sets the interrupts to exactly these events, 0 switches all off.
 * PARAM: uuart is not UUART0; events has a bit outside UUART_EVENTS_ALL.
 * STATE: module clock off (FULL); the UART protocol is not active.
 * Caller: not while the handler calls it too (three registers); a transmit event needs a first word
 * from the thread. A flag that is already set raises its interrupt at once: clear the old ones
 * first (UUART_ClearFlags). */
/* Level: PARAM[r] STATE[r] */
SPL_Status UUART_SetInterrupts(UUART_T *uuart, uint32_t events);

/* Switches the PDMA requests to exactly UUART_DMA_TX | UUART_DMA_RX, 0 switches both off.
 * PARAM: uuart is not UUART0; requests has another bit.
 * STATE: module clock off (FULL); the UART protocol is not active.
 * Caller: start the PDMA channel first: request lines PDMA_REQUEST_USCI0_TX / _RX, peripheral
 * address UUART_T.TXDAT / RXDAT, items of 8 bits up to 8 data bits without error report, else 16
 * bits. A line error stops the receive requests (TRM 6.20.5) and nothing else tells it: enable
 * UUART_EVENT_LINE_ERROR, then read the word, clear the flags and call this function again. */
/* Level: PARAM[r] STATE[r] */
SPL_Status UUART_DmaConfig(UUART_T *uuart, uint32_t requests);

#ifdef __cplusplus
}
#endif

#endif /* M460_UUART_H */
