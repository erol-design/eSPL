#ifndef M460_UART_H
#define M460_UART_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* UART driver, asynchronous mode (TRM M463/M467 Rev 1.03 section 6.23,
 * Docs/v0.1_UART_CONTRACT.md).
 *
 * Instances UART0..UART9. v0.1 covers plain UART frames (5..8 data bits, parity, 1 or 2 stop
 * bits) with the 16-byte FIFOs, polled, interrupt driven or with PDMA; RS-485 driver enable on
 * nRTS; receive time-out in bit times. Not in v0.1: flow control, RS-485 address detection, LIN,
 * IrDA, single-wire, auto-baud, wake-up.
 *
 * No waits: UART_TryWrite / UART_TryRead return SPL_WOULD_BLOCK when the FIFO cannot take or
 * give a byte; the caller owns the time bound. Baud rate uses divider mode 2
 * (baud = UART clock / (BRD + 2)); the driver does not know the UART clock, the caller states it
 * (clockHz = source frequency / divider chosen with CLK_UartClockConfig).
 *
 * Caller duties: UART clock source selected and module clock enabled (CLK_UartClockConfig,
 * CLK_EnablePeripheralClock); pin functions (SYS_SetPinFunction); NVIC. TRM table 6.23-4: the
 * UART clock must not be above 3 * HCLK for the BRD >= 8 limit this driver checks.
 *
 * Check level: baud rate, frame fields, flag mask and interrupt mask are checked at every level.
 * FULL only (caller duty at FAST): the instance pointer, NULL pointers, module clock.
 *
 * Concurrency: one owner per instance. UART_EnableInterrupts / UART_DisableInterrupts are
 * read-modify-write on UART_INTEN: thread and handler must not change it at the same time (mask
 * the UART interrupt line around the thread-side call). */

#define UART_PARITY_OFF 0U
#define UART_PARITY_ODD_BIT 1U
#define UART_PARITY_EVEN_BIT 2U

/* Line error flags of UART_FIFOSTS that UART_TryRead reports and UART_ClearStatusFlags clears. */
#define UART_LINE_ERROR_FLAGS                                                                      \
    (UART_FIFOSTS_RXOVIF_Msk | UART_FIFOSTS_PEF_Msk | UART_FIFOSTS_FEF_Msk | UART_FIFOSTS_BIF_Msk)

/* Every write-1-to-clear flag of UART_FIFOSTS. */
#define UART_CLEARABLE_FLAGS                                                                       \
    (UART_LINE_ERROR_FLAGS | UART_FIFOSTS_ABRDIF_Msk | UART_FIFOSTS_ABRDTOIF_Msk |                 \
     UART_FIFOSTS_ADDRDETF_Msk | UART_FIFOSTS_TXOVIF_Msk)

/* Interrupt enables offered in v0.1 (UART_INTEN bits). RXTOIEN needs UART_RxTimeoutConfig. */
#define UART_INTERRUPTS_OFFERED                                                                    \
    (UART_INTEN_RDAIEN_Msk | UART_INTEN_THREIEN_Msk | UART_INTEN_RLSIEN_Msk |                      \
     UART_INTEN_BUFERRIEN_Msk | UART_INTEN_TXENDIEN_Msk | UART_INTEN_RXTOIEN_Msk)

/* UART_DirectionConfig: level of the nRTS pin while a frame is sent (RS-485 driver enable). */
#define UART_DIRECTION_OFF 0U
#define UART_DIRECTION_HIGH 1U
#define UART_DIRECTION_LOW 2U
#define UART_DIRECTION_HOLD_MAX 0xFFFFU

/* Receive time-out in bit times. Below 12 a frame would time out between its own characters. */
#define UART_RX_TIMEOUT_MIN 12U
#define UART_RX_TIMEOUT_MAX 255U

/* UART_DmaConfig: requests to the PDMA. */
#define UART_DMA_TX UART_INTEN_TXPDMAEN_Msk
#define UART_DMA_RX UART_INTEN_RXPDMAEN_Msk

typedef struct
{
    uint32_t clockHz; /* UART clock after its divider, stated by the caller */
    uint32_t baud;    /* requested baud rate */
    uint8_t dataBits; /* 5..8 */
    uint8_t parity;   /* UART_PARITY_* */
    uint8_t stopBits; /* 1 or 2 (2 means 1.5 with 5 data bits, TRM UART_LINE.NSB) */
} UART_InitTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* *baud = baud rate the divider really produces for clockHz and the requested baud.
 * Pure calculation, no register access.
 * PARAM: actual is NULL; clockHz or baud is 0; no divider 10..65537 (BRD 8..65535) gives a rate
 * within 1 % of the request (error taken against the request; of the two dividers next to
 * clockHz / baud, or the end of the range, the nearer rate wins).
 * Caller: none */
/* Level: PARAM[F,r] */
SPL_Status UART_CalcBaud(uint32_t clockHz, uint32_t baud, uint32_t *actual);

/* Configures one UART for plain asynchronous frames and leaves it ready to send and receive with
 * every interrupt enable off. Write order: UART_INTEN = 0; TX / RX disabled
 * (UART_FUNCSEL.TXRXDIS) while UART_LINE (frame) and UART_BAUD (mode 2) are written and read back
 * (BAUD: mode bits only, HW-019); UART_FUNCSEL = UART function, TX / RX enabled; both FIFOs reset
 * (RX trigger level 1 byte) with TX / RX on; every write-1-to-clear flag of UART_FIFOSTS cleared.
 * Not touched: UART_MODEM, UART_TOUT, UART_ALTCTL, wake-up registers (reset values unless the
 * caller changed them; SYS_ResetPeripheral restores them). Second call: allowed when the instance
 * is idle; reconfigures.
 * PARAM: uart is not UART0..UART9; cfg is NULL; dataBits not 5..8; parity or stopBits out of
 * range; baud / clockHz as UART_CalcBaud.
 * STATE: module clock off.
 * BUSY: a frame is still being sent (TXEMPTYF = 0) or received (RXIDLE = 0): the FIFO reset and
 * the new baud rate would cut it. Also when a frame starts during the call, before the FIFO reset
 * (RXIDLE is read again just before it).
 * HW: UART_LINE or the mode bits of UART_BAUD do not read back as written. The divider field is
 * not compared: it reads the old value for a moment after the write (HW-019).
 * State on failure: PARAM / STATE / BUSY at entry: nothing written. BUSY before the FIFO reset:
 * the new setting is written and TX / RX are on, the FIFOs are not reset: call again when idle.
 * HW: interrupts off, TX / RX disabled
 * (TXRXDIS = 1), FIFOs not reset; UART_TryWrite, UART_EnableInterrupts, UART_DirectionConfig,
 * UART_RxTimeoutConfig and UART_DmaConfig answer STATE until UART_Init succeeds (a UART_BAUD that
 * takes no value at all and still holds an old setting cannot be marked).
 * Recovery: BUSY: poll UART_IsTxComplete, call again. HW: call again; a second SPL_ERR_HW is a
 * hardware fault.
 * Caller: module clock enabled and clockHz true; pins configured; this call discards bytes still
 * in the RX FIFO. */
/* Level: PARAM[F,r] STATE[F] HW[r] BUSY[r] */
SPL_Status UART_Init(UART_T *uart, const UART_InitTypeDef *cfg);

/* Stops one UART: interrupt enables off, TX and RX disabled (TXRXDIS). A frame being received
 * is finished by the hardware, then RX stops, also when the line goes on. The FIFOs are not reset
 * here (a reset with RX on would race that frame): the RX FIFO content is undefined until the next
 * UART_Init, which resets both FIFOs. UART_TryWrite, UART_EnableInterrupts, UART_DirectionConfig,
 * UART_RxTimeoutConfig and UART_DmaConfig answer STATE until then (UART_BAUD is 0).
 * PARAM: uart is not UART0..UART9.
 * STATE: module clock off.
 * BUSY: a frame is still being sent (TXEMPTYF = 0; nothing written, or only the interrupts and PDMA
 * requests off when the byte came during this call) or received (then also TX and RX disabled:
 * UART_TryWrite answers STATE). Recovery: BUSY: call again; a received frame ends at the latest
 * after one frame time. Caller: stop the PDMA channel and call UART_DmaConfig with 0 (no requests)
 * before, a word on its way cannot be seen here; no UART_TryRead on the
 * stopped instance before the next UART_Init; disable the module clock afterwards if wanted
 * (CLK_DisablePeripheralClock). */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status UART_DeInit(UART_T *uart);

/* Puts one byte in the TX FIFO.
 * PARAM: uart is not UART0..UART9.
 * STATE: module clock off (FULL); no good UART_Init since the reset or UART_DeInit; TX and RX are
 * off because UART_DirectionConfig answered BUSY: call that one again first.
 * WOULD_BLOCK: TX FIFO full; nothing written.
 * Caller: one writer per instance. */
/* Level: PARAM[F] STATE[F,r] WOULD_BLOCK[r] */
SPL_Status UART_TryWrite(UART_T *uart, uint8_t data);

/* Takes one byte from the RX FIFO.
 * PARAM: uart is not UART0..UART9; data is NULL.
 * STATE: module clock off.
 * HW: a line error flag is set (overrun, parity, framing, break: UART_LINE_ERROR_FLAGS). Nothing
 * is read; the FIFO and the flags are unchanged.
 * WOULD_BLOCK: RX FIFO empty.
 * State on failure: *data unchanged, FIFO unchanged.
 * Recovery: HW: read the flags with UART_GetStatusFlags, clear them with UART_ClearStatusFlags;
 * the bytes still in the FIFO may include the damaged one: the protocol layer decides whether to
 * read on or to drop them.
 * Caller: one reader per instance. */
/* Level: PARAM[F] STATE[F] HW[r] WOULD_BLOCK[r] */
SPL_Status UART_TryRead(UART_T *uart, uint8_t *data);

/* *complete = 1 when the TX FIFO is empty and the stop bit of the last byte has been sent
 * (TXEMPTYF), else 0. No side effect.
 * PARAM: uart is not UART0..UART9; complete is NULL.
 * STATE: module clock off.
 * Caller: none */
/* Level: PARAM[F] STATE[F] */
SPL_Status UART_IsTxComplete(UART_T *uart, uint8_t *complete);

/* *flags = UART_FIFOSTS (UART_FIFOSTS_*_Msk bits). No side effect.
 * PARAM: uart is not UART0..UART9; flags is NULL.
 * STATE: module clock off.
 * Caller: none */
/* Level: PARAM[F] STATE[F] */
SPL_Status UART_GetStatusFlags(UART_T *uart, uint32_t *flags);

/* Clears the given write-1-to-clear flags of UART_FIFOSTS: one direct write of the mask (no
 * read-modify-write: other flags are not lost), then a read-back as ordering barrier.
 * PARAM: uart is not UART0..UART9; flags is 0 or has a bit outside UART_CLEARABLE_FLAGS.
 * STATE: module clock off.
 * Caller: clear only the flags that were read and handled. */
/* Level: PARAM[F,r] STATE[F] */
SPL_Status UART_ClearStatusFlags(UART_T *uart, uint32_t flags);

/* Sets the given interrupt enable bits of UART_INTEN.
 * PARAM: uart is not UART0..UART9; interrupts is 0 or has a bit outside
 * UART_INTERRUPTS_OFFERED.
 * STATE: module clock off (FULL); no good UART_Init.
 * Caller: a flag that is already set (overrun, parity, framing, break) raises its interrupt at
 * once: clear the old ones first (UART_ClearStatusFlags). Read-modify-write of UART_INTEN, not
 * atomic: mask the UART interrupt line when the handler also changes UART_INTEN; NVIC enable /
 * priority. */
/* Level: PARAM[F,r] STATE[F,r] */
SPL_Status UART_EnableInterrupts(UART_T *uart, uint32_t interrupts);

/* Clears the given interrupt enable bits of UART_INTEN.
 * PARAM: uart is not UART0..UART9; interrupts is 0 or has a bit outside
 * UART_INTERRUPTS_OFFERED.
 * STATE: module clock off.
 * Caller: as UART_EnableInterrupts. */
/* Level: PARAM[F,r] STATE[F] */
SPL_Status UART_DisableInterrupts(UART_T *uart, uint32_t interrupts);

/* Lets the hardware drive nRTS as the driver enable of an RS-485 transceiver: active from the
 * start bit to the last stop bit plus holdClocks UART clocks. Outside a transmission, and after a
 * later UART_Init or UART_DeInit, the pin stays at the inactive level, so the bus is released.
 * PARAM: uart is not UART0..UART9 (FULL); direction is not UART_DIRECTION_*; holdClocks above
 * 65535.
 * STATE: module clock off (FULL); no good UART_Init; the PDMA request of TX is on (UART_DmaConfig).
 * BUSY: a frame is in flight, or TX / RX have not stopped yet (then they are disabled until the
 * call succeeds, and UART_TryWrite answers STATE); call again.
 * State on failure: PARAM / STATE: nothing written.
 * Interrupts: switch THRE off before this call. After BUSY the transmitter can be off; the THRE
 * flag falls with a written byte only, so a handler that gets STATE from UART_TryWrite is entered
 * again and again and this call is never repeated. Caller: after UART_Init, which switches the
 * function off; pin function of nRTS after this call, so that the pin starts inactive. A
 * transceiver whose receiver stays on during transmission returns every sent byte to RXD: connect
 * /RE to nRTS too, or discard the echo. Bound the polling.
 */
/* Level: PARAM[F,r] STATE[F,r] BUSY[r] */
SPL_Status UART_DirectionConfig(UART_T *uart, uint32_t direction, uint32_t holdClocks);

/* Sets the receive time-out: after bitTimes without a new character while the RX FIFO is not
 * empty, UART_IsRxTimeout gives 1 and the RXTOIEN interrupt is raised. 0 switches it off.
 * PARAM: uart is not UART0..UART9 (FULL); bitTimes is not 0 and not 12..255.
 * STATE: module clock off (FULL); bitTimes is not 0 and there was no good UART_Init.
 * Caller: after UART_Init, which switches it off. With PDMA reception the FIFO is empty and this
 * time-out does not come: use PDMA_TimeoutConfig of the receive channel. Not atomic, as
 * UART_EnableInterrupts. */
/* Level: PARAM[F,r] STATE[F,r] */
SPL_Status UART_RxTimeoutConfig(UART_T *uart, uint32_t bitTimes);

/* *expired = 1: the receive time-out is over and the FIFO still holds bytes. No side effect;
 * reading the bytes clears it.
 * PARAM: uart is not UART0..UART9; expired is NULL.
 * STATE: module clock off (FULL); a PDMA request is on (UART_DmaConfig): RXTOIF is valid only
 * with both off (TRM UART_INTSTS); *expired not written.
 * Caller: none */
/* Level: PARAM[F] STATE[F,r] */
SPL_Status UART_IsRxTimeout(UART_T *uart, uint8_t *expired);

/* Switches the PDMA requests on and off: requests = UART_DMA_TX | UART_DMA_RX, or 0.
 * PARAM: uart is not UART0..UART9 (FULL); requests has another bit.
 * STATE: module clock off (FULL); requests is not 0 and there was no good UART_Init or
 * TX and RX are off, see UART_TryWrite.
 * Caller: start the PDMA channel first; peripheral address UART_T.DAT, 8-bit items. With the line
 * status interrupt on, a break, frame or parity error stops the requests of both directions until
 * UART_ClearStatusFlags (TRM INTEN.TXPDMAEN, RXPDMAEN notes); with it off the requests go on. Not
 * atomic, as UART_EnableInterrupts. */
/* Level: PARAM[F,r] STATE[F,r] */
SPL_Status UART_DmaConfig(UART_T *uart, uint32_t requests);

#ifdef __cplusplus
}
#endif

#endif /* M460_UART_H */
