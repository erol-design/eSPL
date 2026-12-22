#ifndef M460_QSPI_H
#define M460_QSPI_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* QSPI driver, QSPI0 and QSPI1 as master or slave (TRM M463/M467 Rev 1.03 section 6.28,
 * Docs/v0.1_QSPI_CONTRACT.md). Every transfer mode of the hardware: full duplex on one line,
 * receive-only, half duplex on one line, 2-bit (two full duplex streams), dual and quad I/O, TX
 * double transfer rate; 8..32 bits, MSB or LSB first, byte reorder, select by program,
 * automatic or absent (3-wire slave), slave time-out and slave events.
 *
 * Bring-up: module clock and kernel clock (CLK), pins (SYS), then
 *   QSPI_StructInit -> QSPI_Init -> QSPI_SetTransfer (optional) -> QSPI_Enable (poll while BUSY)
 * Memory read with a change of the line mode inside one select:
 *   QSPI_SetSelect(1) -> command words by QSPI_Write -> QSPI_Disable (poll) -> QSPI_SetTransfer
 *   (or QSPI_SetLines) -> QSPI_Enable (poll) -> one QSPI_Write per word to receive -> QSPI_Read
 *   ... -> QSPI_SetSelect(0)
 * Recovery from an overrun or a slave TX underflow: QSPI_Disable (poll) -> QSPI_ResetFifo ->
 * QSPI_Enable (poll).
 *
 * Lines (master names; a slave drives MISO where the master drives MOSI): full duplex: MOSI0 out,
 * MISO0 in. Half duplex: MOSI0 only, in or out. 2-bit: word n on MOSI0 / MISO0, word n + 1 on
 * MOSI1 / MISO1 at the same time. Dual: MOSI0 even, MISO0 odd bits. Quad: MOSI0, MISO0, MOSI1,
 * MISO1 = bit 0, 1, 2, 3 of each nibble. Half duplex, dual and quad have one direction at a time.
 *
 * Caller duties: the kernel clock must not be faster than HCLK (TRM 6.28.5). As slave the kernel
 * clock samples the bus: select active edge to first clock edge and select inactive time both
 * need at least 3 kernel clocks; the bus clock of the master: TRM 6.28.2 names up to 50 MHz, the
 * data sheet slave timing (DS Rev 1.03 8.6.2) is given for 20 MHz; the driver does not know the
 * bus clock of a slave and refuses nothing. As for SPI: the select stays active over every phase
 * of one device command (QSPI_SetSelect); in full duplex and 2-bit mode every word sent brings one
 * received word, which the caller reads or discards, and the receive FIFO is emptied (QSPI_Read
 * until BUSY) before a read phase whose words matter.
 *
 * Check level: instance, NULL and module clock checks are FULL only. Configuration values, flag
 * masks, the order of the calls, the mode combinations and the FIFO state are checked at every
 * level.
 *
 * Every BUSY answer: nothing written unless the function says so; call again with a bound, and on
 * expiry take the recovery path (QSPI_Disable, SYS_ResetPeripheral of the unit) and report the
 * error up. Devices with other settings on one bus: QSPI_Disable (poll) -> QSPI_Init or
 * QSPI_SetTransfer -> QSPI_Enable before the command of each device.
 *
 * Concurrency: QSPI_Read, QSPI_Write, QSPI_ReadFlags and QSPI_ClearFlags (one store) are safe in an
 * interrupt handler while the thread uses the other direction, QSPI_SetInterrupts as described
 * there. Everything else: one context; QSPI_Disable and QSPI_SetSelect read BUSY and then write,
 * so a handler that writes words must be masked around them (or have written its last word).
 * Interrupt-driven transfers: the driver keeps no transfer state; the caller tracks the words
 * left, starts no new transfer before the last word of the previous one is read (or BUSY is clear,
 * TX only), and only then calls QSPI_SetSelect(0) or QSPI_Disable. */

#define QSPI_ROLE_MASTER 0U
#define QSPI_ROLE_SLAVE 1U

/* Idle level of the clock and sampling edge (CPOL / CPHA). */
#define QSPI_CLOCK_MODE_0 0U /* idle low, sample on the rising edge */
#define QSPI_CLOCK_MODE_1 1U /* idle low, sample on the falling edge */
#define QSPI_CLOCK_MODE_2 2U /* idle high, sample on the falling edge */
#define QSPI_CLOCK_MODE_3 3U /* idle high, sample on the rising edge */

#define QSPI_ORDER_MSB_FIRST 0U
#define QSPI_ORDER_LSB_FIRST 1U

/* Slave select. ACTIVE_*: master: by QSPI_SetSelect; slave: the polarity of the input. AUTO_*:
 * master only, the controller drives the line around each word (inactive between words only with
 * suspendClocks of at least 3, always active in receive-only mode). NONE: slave only, 3-wire, no
 * select line: nothing resynchronises the bit counter after a disturbed clock. */
#define QSPI_SELECT_ACTIVE_LOW 0U
#define QSPI_SELECT_ACTIVE_HIGH 1U
#define QSPI_SELECT_AUTO_LOW 2U
#define QSPI_SELECT_AUTO_HIGH 3U
#define QSPI_SELECT_NONE 4U

#define QSPI_DIRECTION_IN 0U
#define QSPI_DIRECTION_OUT 1U

/* Transfer modes of QSPI_SetTransfer, one of them, TX_DTR may be added. */
#define QSPI_TRANSFER_FULL_DUPLEX 0U     /* direction OUT; QSPI_Init sets this mode */
#define QSPI_TRANSFER_RX_ONLY 1U         /* master, direction IN: clocks without words to send */
#define QSPI_TRANSFER_HALF_DUPLEX 2U     /* one data line, direction IN or OUT */
#define QSPI_TRANSFER_TWO_BIT 3U         /* two full duplex streams, direction OUT */
#define QSPI_TRANSFER_TWO_BIT_RX_ONLY 4U /* master, direction IN */
#define QSPI_TRANSFER_DUAL 5U            /* direction IN or OUT; 8, 16, 24 or 32 bits */
#define QSPI_TRANSFER_QUAD 6U            /* direction IN or OUT; 8, 16, 24 or 32 bits */
#define QSPI_TRANSFER_TX_DTR 0x10U       /* master, OUT, with FULL_DUPLEX, DUAL or QUAD */

#define QSPI_CLOCK_DIVIDER_MAX 512U
#define QSPI_FIFO_LEVELS 8U
#define QSPI_SLAVE_TIMEOUT_MAX 65535U

/* Flags of QSPI_ReadFlags (QSPIx_STATUS bits). The EVENT flags except the two thresholds stay until
 * QSPI_ClearFlags. */
#define QSPI_EVENT_UNIT QSPI_STATUS_UNITIF_Msk             /* one word transferred */
#define QSPI_EVENT_SELECT_ACTIVE QSPI_STATUS_SSACTIF_Msk   /* slave: select became active */
#define QSPI_EVENT_SELECT_INACTIVE QSPI_STATUS_SSINAIF_Msk /* slave: select became inactive */
#define QSPI_EVENT_SLAVE_TIMEOUT QSPI_STATUS_SLVTOIF_Msk   /* slave: word not ended in time */
#define QSPI_EVENT_BIT_COUNT QSPI_STATUS_SLVBEIF_Msk       /* slave: select ended inside a word */
#define QSPI_EVENT_UNDERRUN QSPI_STATUS_SLVURIF_Msk    /* slave: frame with TX underflow ended */
#define QSPI_EVENT_RX_OVERRUN QSPI_STATUS_RXOVIF_Msk   /* receive FIFO was full: words lost */
#define QSPI_EVENT_RX_TIMEOUT QSPI_STATUS_RXTOIF_Msk   /* unread data for 64 / 576 clocks */
#define QSPI_EVENT_TX_UNDERFLOW QSPI_STATUS_TXUFIF_Msk /* slave: nothing to transmit */
#define QSPI_EVENT_RX_THRESHOLD QSPI_STATUS_RXTHIF_Msk /* more than rxThreshold words waiting */
#define QSPI_EVENT_TX_THRESHOLD QSPI_STATUS_TXTHIF_Msk /* at most txThreshold words waiting */
#define QSPI_EVENTS_CLEARABLE                                                                      \
    (QSPI_EVENT_UNIT | QSPI_EVENT_SELECT_ACTIVE | QSPI_EVENT_SELECT_INACTIVE |                     \
     QSPI_EVENT_SLAVE_TIMEOUT | QSPI_EVENT_BIT_COUNT | QSPI_EVENT_UNDERRUN |                       \
     QSPI_EVENT_RX_OVERRUN | QSPI_EVENT_RX_TIMEOUT | QSPI_EVENT_TX_UNDERFLOW)
#define QSPI_EVENTS_ALL (QSPI_EVENTS_CLEARABLE | QSPI_EVENT_RX_THRESHOLD | QSPI_EVENT_TX_THRESHOLD)
#define QSPI_STATE_BUSY QSPI_STATUS_BUSY_Msk           /* transfer running; RX only: not full */
#define QSPI_STATE_SELECT_LEVEL QSPI_STATUS_SSLINE_Msk /* slave: level of the select pin */
#define QSPI_STATE_RX_EMPTY QSPI_STATUS_RXEMPTY_Msk
#define QSPI_STATE_RX_FULL QSPI_STATUS_RXFULL_Msk
#define QSPI_STATE_TX_EMPTY QSPI_STATUS_TXEMPTY_Msk
#define QSPI_STATE_TX_FULL QSPI_STATUS_TXFULL_Msk

#define QSPI_DMA_NONE 0U
#define QSPI_DMA_TX QSPI_PDMACTL_TXPDMAEN_Msk
#define QSPI_DMA_RX QSPI_PDMACTL_RXPDMAEN_Msk

typedef struct
{
    uint32_t clockMode;     /* QSPI_CLOCK_MODE_* */
    uint32_t dataBits;      /* 8..32 bits per word (dual and quad: 8, 16, 24 or 32) */
    uint32_t clockDivider;  /* master: bus clock = kernel clock / 1..512; slave: 1 */
    uint32_t suspendClocks; /* master: n + 0.5 clocks between two words (bytes with byteReorder),
                               0..15 */
    uint32_t rxThreshold;   /* 0..7 */
    uint32_t txThreshold;   /* 0..7 */
    uint32_t interrupts;    /* QSPI_EVENT_* that raise the interrupt, see QSPI_SetInterrupts */
    uint32_t role;          /* QSPI_ROLE_* */
    uint32_t order;         /* QSPI_ORDER_* */
    uint32_t select;        /* QSPI_SELECT_*; AUTO only master, NONE only slave */
    uint32_t byteReorder;   /* 1: the low byte of a word goes first, each byte MSB first; 16, 24,
                               32 bits and MSB first only; not with dual or quad */
    uint32_t slaveTimeout;  /* slave: kernel clocks from a bus clock to the end of the word, 0 off,
                               1..65535; master: 0 */
    uint32_t slaveTimeoutReset; /* slave: 1 resets the TX and RX logic at the time-out; master: 0 */
    uint32_t underflowLevel;    /* slave: level of the data output in a TX underflow, 0 or 1;
                                   master: 0 */
    uint32_t keepPartialWord;   /* slave: 1 stores a word cut by the select in the receive FIFO,
                                   its bit count by QSPI_ReadPartialBits; master: 0 */
} QSPI_InitTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* Fills cfg: master, mode 0, 8 bits, MSB first, select active low under program control, slowest
 * clock (divider 512), suspend 3, thresholds 0, no interrupt, no byte reorder, slave fields 0.
 * PARAM: cfg is NULL.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status QSPI_StructInit(QSPI_InitTypeDef *cfg);

/* Writes the configuration with the full duplex mode on one line and the select inactive; clears
 * the event flags, switches the PDMA requests off and starts a reset of both FIFOs. The controller
 * stays disabled.
 * PARAM: qspi is not QSPI0 or QSPI1, cfg is NULL (FULL); a configuration value is not allowed:
 * a slave with clockDivider not 1, AUTO select in a slave, NONE in a master, a slave field not 0
 * in a master, byteReorder with 8..15, 17..23, 25..31 bits or LSB first.
 * STATE: the module clock is off (FULL); the controller is enabled (QSPI_Disable first); the
 * logic is still busy while disabled: a slave was switched off inside a word (QSPI_Disable
 * answered HW, HW-088); SYS_ResetPeripheral of the unit ends it.
 * BUSY: a disable is still in progress.
 * HW: a register does not read back.
 * State on failure: nothing written. HW: a disabled master, select inactive (its polarity is
 * kept), interrupts off; QSPI_Enable, QSPI_ResetFifo, QSPI_SetTransfer, QSPI_SetLines, QSPI_Write,
 * QSPI_SetSelect(1), QSPI_SetInterrupts with an event and PDMA requests answer STATE until
 * QSPI_Init succeeds (not when CTL itself does not take the write). Where another master drives SS
 * and CLK, give the pins back to GPIO input before the next attempt.
 * Caller: interrupts are not checked against the role: SELECT_*, SLAVE_TIMEOUT, BIT_COUNT,
 * UNDERRUN and TX_UNDERFLOW come only in a slave (the select events only with a select line).
 * TX_THRESHOLD is a level and true while the FIFO is empty: it raises no interrupt before
 * QSPI_Enable (HW-081), after it the interrupt repeats until words are written or
 * QSPI_SetInterrupts switches it off. Leave it out here and switch it on when there are words to
 * send. */
/* Level: PARAM[F,r] STATE[r] HW[r] BUSY[r] */
SPL_Status QSPI_Init(QSPI_T *qspi, const QSPI_InitTypeDef *cfg);

/* Clears the event flags and enables the controller. A master starts when QSPI_Write or the PDMA
 * supplies a word, in a receive-only mode at once. Already enabled: SPL_OK, nothing written (the
 * flags of the running transfer stay).
 * PARAM: qspi is not QSPI0 or QSPI1 (FULL).
 * STATE: the module clock is off (FULL); QSPI_Init or QSPI_SetTransfer failed (every level; after
 * a chip reset the missing QSPI_Init is not seen).
 * BUSY: the FIFO reset is still in progress, or the last QSPI_Disable has not ended (SPIENSTS);
 * nothing written, call again.
 * HW: the enable bit does not read back.
 * Caller: bound the polling (a stopped kernel clock keeps the reset pending for ever). */
/* Level: STATE[r] HW[r] BUSY[r] */
SPL_Status QSPI_Enable(QSPI_T *qspi);

/* Switches the controller off. The select line keeps its level (a master command may go on in
 * another line mode).
 * PARAM: qspi is not QSPI0 or QSPI1 (FULL).
 * STATE: the module clock is off (FULL); PDMA requests are on (a running PDMA transfer would be
 * cut): after its end QSPI_DmaConfig(QSPI_DMA_NONE) first. Nothing written.
 * BUSY: a master transfer runs (a receive-only master until its receive FIFO is full, HW-087); a
 * slave may still be clocked: a slave with a select line is selected, a 3-wire slave is BUSY
 * (inside a word, or words wait in its TX FIFO: TRM STATUS.BUSY, HW-090); or the disable is in
 * progress. The controller stays on; call again.
 * HW: the controller is off but its logic stays busy (board HW-088, TRM silent: a controller
 * switched off inside a word). QSPI_Init answers STATE until SYS_ResetPeripheral of the unit.
 * Caller: bound the polling; a slave stays on until the master has ended the select (3-wire: the
 * word, and has read the TX FIFO); on expiry SYS_ResetPeripheral. Read the received words before:
 * the disable empties the receive FIFO, master and slave (board HW-087, TRM silent). Before sleep:
 * release the select (QSPI_SetSelect(0)) and put the pins into a defined state (SYS / GPIO); the
 * driver leaves them. */
/* Level: STATE[r] HW[r] BUSY[r] */
SPL_Status QSPI_Disable(QSPI_T *qspi);

/* Starts a reset of both FIFOs and of the transmit and receive logic (also the way out of a slave
 * TX underflow without a select line).
 * PARAM: qspi is not QSPI0 or QSPI1 (FULL).
 * STATE: the module clock is off (FULL); the controller is enabled; QSPI_Init or QSPI_SetTransfer
 * failed.
 * BUSY: a disable is still in progress.
 * Caller: read waiting data before; QSPI_Enable is BUSY until the reset is over. */
/* Level: STATE[r] BUSY[r] */
SPL_Status QSPI_ResetFifo(QSPI_T *qspi);

/* Sets the transfer mode (QSPI_TRANSFER_*, plus QSPI_TRANSFER_TX_DTR) and its direction. Starts a
 * reset of both FIFOs: the words received during the command phase are gone.
 * PARAM: qspi is not QSPI0 or QSPI1 (FULL); transfer or direction is another value, or the
 * direction does not fit the mode (see QSPI_TRANSFER_*); TX_DTR with another mode or IN.
 * STATE: the module clock is off (FULL); the controller is enabled; QSPI_Init or the last call of
 * this function failed; the mode does not fit the configuration: RX_ONLY, TWO_BIT_RX_ONLY and
 * TX_DTR in a slave; DUAL and QUAD with a word length that is not 8, 16, 24 or 32, with
 * byteReorder or in a slave without select line (TRM 6.28.5); TX_DTR with suspendClocks not 0 or
 * with clock mode 0 or 2 (TRM CTL: in TX DTR mode TXNEG equals CLKPOL and SUSPITV is 0).
 * BUSY: a disable is still in progress.
 * HW: the mode does not read back.
 * State on failure: PARAM, STATE and BUSY write nothing. HW: as after a failed QSPI_Init, with its
 * exception: start with QSPI_Init again. The select line keeps its level; QSPI_SetSelect(0) works.
 * Call it at once: the unit is back on 1 line, where MOSI0 is an output, and a memory in the middle
 * of a read on 2 or 4 lines drives the same line until its select is released.
 * Caller: read wanted words before. After IN the lines are inputs at once; after OUT they are
 * driven: the device must have released them. 2-bit mode loads a word pair: write the words in
 * pairs. Receive-only: the clock runs from QSPI_Enable until the receive FIFO is full (2-bit: again
 * once 4 words or fewer wait) and goes on as it is read. To stop: stop reading, poll QSPI_Disable
 * until the FIFO is full; the words in it are lost (HW-087). TX DTR: the bus clock is half
 * the divided kernel clock, two bits per clock, the received data are no data. */
/* Level: PARAM[r] STATE[r] HW[r] BUSY[r] */
SPL_Status QSPI_SetTransfer(QSPI_T *qspi, uint32_t transfer, uint32_t direction);

/* QSPI_SetTransfer with FULL_DUPLEX (lines 1, direction OUT), DUAL (2) or QUAD (4); the same
 * answers. PARAM also for another number of lines.
 * Caller: as for QSPI_SetTransfer. */
/* Level: PARAM[r] STATE[r] HW[r] BUSY[r] */
SPL_Status QSPI_SetLines(QSPI_T *qspi, uint32_t lines, uint32_t direction);

/* Puts one word into the transmit FIFO. With direction IN the value is ignored: each word makes the
 * clocks for one received word. A slave fills it right after QSPI_Enable, before the master
 * selects it.
 * PARAM: qspi is not QSPI0 or QSPI1 (FULL).
 * STATE: the module clock is off (FULL); not enabled (the chip drops every word then, HW-075).
 * BUSY: FIFO full; nothing written.
 * Caller: not while the PDMA serves this direction. */
/* Level: STATE[r] BUSY[r] */
SPL_Status QSPI_Write(QSPI_T *qspi, uint32_t data);

/* *data = oldest received word, right-aligned.
 * PARAM: qspi is not QSPI0 or QSPI1, data is NULL (FULL).
 * STATE: the module clock is off (FULL).
 * BUSY: FIFO empty; *data not changed.
 * Caller: not while the PDMA serves this direction. */
/* Level: PARAM[F] BUSY[r] */
SPL_Status QSPI_Read(QSPI_T *qspi, uint32_t *data);

/* *flags = QSPI_EVENT_* and QSPI_STATE_* bits. No side effect.
 * PARAM: qspi is not QSPI0 or QSPI1, flags is NULL (FULL).
 * STATE: the module clock is off (FULL).
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status QSPI_ReadFlags(QSPI_T *qspi, uint32_t *flags);

/* *bits = number of valid bits of the last word that the select cut (slave with keepPartialWord,
 * after QSPI_EVENT_BIT_COUNT; right-aligned in the word that QSPI_Read gives). 0 without
 * keepPartialWord. No side effect.
 * PARAM: qspi is not QSPI0 or QSPI1, bits is NULL (FULL).
 * STATE: the module clock is off (FULL).
 * Caller: read it before the next cut word replaces it. */
/* Level: PARAM[F] */
SPL_Status QSPI_ReadPartialBits(QSPI_T *qspi, uint32_t *bits);

/* Clears event flags; others are not touched.
 * PARAM: qspi is not QSPI0 or QSPI1 (FULL); flags is empty or not inside QSPI_EVENTS_CLEARABLE.
 * STATE: the module clock is off (FULL).
 * Caller: read QSPI_EVENT_RX_OVERRUN (QSPI_ReadFlags) at the end of each transfer, or let it raise
 * the interrupt; after RX_OVERRUN or BIT_COUNT the data of the transfer are not complete. */
/* Level: PARAM[r] */
SPL_Status QSPI_ClearFlags(QSPI_T *qspi, uint32_t flags);

/* Sets which events raise the interrupt: the whole list, QSPI_EVENT_* or 0; the configuration, a
 * running transfer and the flags are not touched. Allowed while the controller is enabled.
 * PARAM: qspi is not QSPI0 or QSPI1 (FULL); events has other bits.
 * STATE: the module clock is off (FULL); QSPI_Init or QSPI_SetTransfer failed and events is not 0.
 * HW: the enables do not read back.
 * Caller: the way to silence QSPI_EVENT_TX_THRESHOLD and QSPI_EVENT_RX_THRESHOLD, which are levels:
 * switch TX_THRESHOLD on when there are words to send and off when no word is left to send, and
 * before QSPI_Disable. May be called in the interrupt handler. It is a read-modify-write of
 * FIFOCTL, for the slave events of SSCTL, for UNIT of CTL: mask the interrupt line in the thread
 * around QSPI_SetTransfer, QSPI_SetLines, QSPI_ResetFifo and QSPI_SetInterrupts, and, when the
 * handler changes the slave events or UNIT, around QSPI_SetSelect, QSPI_Enable and QSPI_Disable. A
 * flag that is already set raises its interrupt at once. Not between QSPI_Init and SPL_OK of
 * QSPI_Enable: the FIFO reset may still run. At FAST it can answer OK while the module clock is
 * off, and the old enables are back with the clock. The TRM asks for a disabled controller; the
 * enable bits alone are measured to work while it runs (QSPI-16..18). The driver does not touch
 * the NVIC: clear stale flags (QSPI_ClearFlags) and the pending bit of QSPI0_IRQn / QSPI1_IRQn,
 * then enable the line, once the data of the handler are ready. The handler acts only on flags
 * whose event is in this list (flags AND list): other flags may be set without an interrupt. */
/* Level: PARAM[r] STATE[r] HW[r] */
SPL_Status QSPI_SetInterrupts(QSPI_T *qspi, uint32_t events);

/* Master with program controlled select: 1 makes the select line active, 0 inactive.
 * PARAM: qspi is not QSPI0 or QSPI1 (FULL); active is above 1.
 * STATE: the module clock is off (FULL); slave, automatic select, or active = 1 after a failed
 * QSPI_Init or QSPI_SetTransfer.
 * BUSY: a transfer is running (a receive-only master while its FIFO is not full: QSPI_Disable
 * first); nothing written.
 * Caller: release it on every error path too. */
/* Level: PARAM[r] STATE[r] BUSY[r] */
SPL_Status QSPI_SetSelect(QSPI_T *qspi, uint32_t active);

/* Sets which directions request the PDMA (QSPI_DMA_TX | QSPI_DMA_RX, or QSPI_DMA_NONE), both in one
 * write (a full duplex master must not start RX before TX).
 * PARAM: qspi is not QSPI0 or QSPI1, requests has other bits.
 * STATE: the module clock is off (FULL); QSPI_Init or QSPI_SetTransfer failed and requests is not
 * QSPI_DMA_NONE; master: RX alone to both, or both to RX alone (TRM PDMACTL notes 1 and 2). Go
 * through QSPI_DMA_NONE or QSPI_DMA_TX. Nothing written.
 * HW: the enables do not read back.
 * Caller: set up and start the PDMA channel first; its item width must hold dataBits. To receive
 * in full duplex, 2-bit, dual or quad mode both directions are needed: the transmit channel makes
 * the clocks; receive-only needs RX alone. With both directions the two PDMA channels have the
 * same item count: a shorter RX count overruns the receive FIFO, a shorter TX count leaves the RX
 * channel waiting. The transfer has ended when the RX channel is done (with RX), or when the TX
 * channel is done and QSPI_ReadFlags shows QSPI_STATE_BUSY clear (TX only); only then
 * QSPI_SetSelect(0), QSPI_DmaConfig(QSPI_DMA_NONE) before QSPI_Disable, or the next transfer. The
 * buffers stay valid and untouched until then; the driver does not refuse a new transfer while one
 * runs. */
/* Level: PARAM[r] STATE[r] HW[r] */
SPL_Status QSPI_DmaConfig(QSPI_T *qspi, uint32_t requests);

#ifdef __cplusplus
}
#endif

#endif /* M460_QSPI_H */
