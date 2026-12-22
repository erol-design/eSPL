#ifndef M460_QSPI_H
#define M460_QSPI_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* QSPI driver, QSPI0 and QSPI1 as master on 1, 2 or 4 data lines (TRM M463/M467 Rev 1.03 section
 * 6.28, Docs/v0.1_QSPI_CONTRACT.md).
 *
 * Bring-up: module clock and kernel clock (CLK), pins (SYS), then
 *   QSPI_StructInit -> QSPI_Init -> QSPI_Enable (poll while SPL_BUSY)
 * Memory read with a change of the line mode inside one select:
 *   QSPI_SetSelect(1) -> command words by QSPI_Write -> QSPI_Disable (poll) -> QSPI_SetLines
 *   -> QSPI_Enable (poll) -> one QSPI_Write per word to receive -> QSPI_Read ... ->
 * QSPI_SetSelect(0) Not in v0.1: slave, 2-bit mode, half duplex, receive-only, byte reorder, double
 * data rate.
 *
 * Lines: 1: MOSI0 out, MISO0 in, full duplex. 2: MOSI0 even, MISO0 odd bits. 4: MOSI0, MISO0,
 * MOSI1, MISO1 = bit 0, 1, 2, 3 of each nibble. 2 and 4 lines have one direction at a time.
 *
 * Caller duties: the kernel clock must not be faster than HCLK (TRM 6.28.5). As for SPI: the select
 * stays active over every phase of one device command (QSPI_SetSelect); with one line every word
 * sent brings one received word, which the caller reads or discards, and the receive FIFO is
 * emptied (QSPI_Read until BUSY) before a read phase whose words matter.
 *
 * Check level: instance, NULL and module clock checks are FULL only. Configuration values, flag
 * masks, the order of the calls and the FIFO state are checked at every level.
 *
 * Concurrency: QSPI_Read, QSPI_Write, QSPI_ReadFlags and QSPI_ClearFlags (one store) are safe in an
 * interrupt handler while the thread uses the other direction, QSPI_SetInterrupts as described
 * there. Everything else: one context. */

/* Idle level of the clock and sampling edge (CPOL / CPHA). */
#define QSPI_CLOCK_MODE_0 0U /* idle low, sample on the rising edge */
#define QSPI_CLOCK_MODE_1 1U /* idle low, sample on the falling edge */
#define QSPI_CLOCK_MODE_2 2U /* idle high, sample on the falling edge */
#define QSPI_CLOCK_MODE_3 3U /* idle high, sample on the rising edge */

#define QSPI_DIRECTION_IN 0U
#define QSPI_DIRECTION_OUT 1U

#define QSPI_CLOCK_DIVIDER_MAX 512U
#define QSPI_FIFO_LEVELS 8U

/* Flags of QSPI_ReadFlags (QSPIx_STATUS bits). The clearable ones stay until QSPI_ClearFlags. */
#define QSPI_EVENT_UNIT QSPI_STATUS_UNITIF_Msk         /* one word transferred */
#define QSPI_EVENT_RX_OVERRUN QSPI_STATUS_RXOVIF_Msk   /* receive FIFO was full: words lost */
#define QSPI_EVENT_RX_TIMEOUT QSPI_STATUS_RXTOIF_Msk   /* unread data for 64 / 576 clocks */
#define QSPI_EVENT_RX_THRESHOLD QSPI_STATUS_RXTHIF_Msk /* more than rxThreshold words waiting */
#define QSPI_EVENT_TX_THRESHOLD QSPI_STATUS_TXTHIF_Msk /* at most txThreshold words waiting */
#define QSPI_EVENTS_CLEARABLE (QSPI_EVENT_UNIT | QSPI_EVENT_RX_OVERRUN | QSPI_EVENT_RX_TIMEOUT)
#define QSPI_EVENTS_ALL (QSPI_EVENTS_CLEARABLE | QSPI_EVENT_RX_THRESHOLD | QSPI_EVENT_TX_THRESHOLD)
#define QSPI_STATE_BUSY QSPI_STATUS_BUSY_Msk /* transfer running */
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
    uint32_t dataBits;      /* 8, 16, 24 or 32 bits per word, MSB first */
    uint32_t clockDivider;  /* bus clock = kernel clock / 1..512 */
    uint32_t suspendClocks; /* n + 0.5 clocks between two words, 0..15 */
    uint32_t rxThreshold;   /* 0..7 */
    uint32_t txThreshold;   /* 0..7 */
    uint32_t interrupts;    /* QSPI_EVENT_* that raise the interrupt, see QSPI_SetInterrupts */
} QSPI_InitTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* Fills cfg: mode 0, 8 bits, slowest clock (divider 512), suspend 3, thresholds 0, no interrupt.
 * PARAM: cfg is NULL.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status QSPI_StructInit(QSPI_InitTypeDef *cfg);

/* Writes the configuration: master, 1 line, select active low, inactive and under program control;
 * clears the event flags, switches the PDMA requests off and starts a reset of both FIFOs. The
 * controller stays disabled.
 * PARAM: qspi is not QSPI0 or QSPI1, cfg is NULL (FULL); a configuration value is not allowed.
 * STATE: the module clock is off (FULL); the controller is enabled (QSPI_Disable first).
 * BUSY: a disable is still in progress.
 * HW: a register does not read back.
 * State on failure: nothing written. HW: disabled, interrupts off; QSPI_Enable, QSPI_SetLines,
 * QSPI_Write, QSPI_SetSelect(1), QSPI_SetInterrupts with an event and PDMA requests answer STATE
 * until QSPI_Init succeeds (not when CTL itself does not take the write).
 * Caller: TX_THRESHOLD is a level and true while the FIFO is empty: it raises no interrupt before
 * QSPI_Enable (HW-081), after it the interrupt repeats until words are written or
 * QSPI_SetInterrupts switches it off. Leave it out here and switch it on when there are words to
 * send. */
/* Level: PARAM[F,r] STATE[r] HW[r] BUSY[r] */
SPL_Status QSPI_Init(QSPI_T *qspi, const QSPI_InitTypeDef *cfg);

/* Clears the event flags and enables the controller.
 * PARAM: qspi is not QSPI0 or QSPI1 (FULL).
 * STATE: the module clock is off (FULL); QSPI_Init or QSPI_SetLines failed (every level; after a
 * chip reset the missing QSPI_Init is not seen).
 * BUSY: the FIFO reset is still in progress, or the last QSPI_Disable has not ended (SPIENSTS);
 * nothing written, call again.
 * HW: the enable bit does not read back.
 * Caller: bound the polling (a stopped kernel clock keeps the reset pending for ever). */
/* Level: STATE[r] HW[r] BUSY[r] */
SPL_Status QSPI_Enable(QSPI_T *qspi);

/* Switches the PDMA requests and the controller off. The select line keeps its level.
 * PARAM: qspi is not QSPI0 or QSPI1 (FULL).
 * STATE: the module clock is off (FULL).
 * BUSY: a transfer runs (nothing written), or the disable is in progress; call again.
 * Caller: bound the polling. */
/* Level: BUSY[r] */
SPL_Status QSPI_Disable(QSPI_T *qspi);

/* Sets 1, 2 or 4 data lines and, for 2 and 4, the direction (1 line: QSPI_DIRECTION_OUT). Starts a
 * reset of both FIFOs: the words received during the command phase are gone.
 * PARAM: qspi is not QSPI0 or QSPI1 (FULL); lines or direction is another value.
 * STATE: the module clock is off (FULL); the controller is enabled; QSPI_Init or the last call of
 * this function failed.
 * BUSY: a disable is still in progress.
 * HW: the mode does not read back.
 * State on failure: PARAM, STATE and BUSY write nothing. HW: as after a failed QSPI_Init, with its
 * exception: start with QSPI_Init again. The select line keeps its level; QSPI_SetSelect(0) works.
 * Call it at once: the unit is back on 1 line, where MOSI0 is an output, and a memory in the middle
 * of a read on 2 or 4 lines drives the same line until its select is released. Caller: read wanted
 * words before. After IN the lines are inputs at once; after OUT they are driven: the memory must
 * have released them. */
/* Level: PARAM[r] STATE[r] HW[r] BUSY[r] */
SPL_Status QSPI_SetLines(QSPI_T *qspi, uint32_t lines, uint32_t direction);

/* Puts one word into the transmit FIFO. With direction IN the value is ignored: each word makes the
 * clocks for one received word.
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

/* Clears event flags; others are not touched.
 * PARAM: qspi is not QSPI0 or QSPI1 (FULL); flags is empty or not inside QSPI_EVENTS_CLEARABLE.
 * STATE: the module clock is off (FULL).
 * Caller: after RX_OVERRUN the data of the transfer are not complete. */
/* Level: PARAM[r] */
SPL_Status QSPI_ClearFlags(QSPI_T *qspi, uint32_t flags);

/* Sets which events raise the interrupt: the whole list, QSPI_EVENT_* or 0; the configuration, a
 * running transfer and the flags are not touched. Allowed while the controller is enabled.
 * PARAM: qspi is not QSPI0 or QSPI1 (FULL); events has other bits.
 * STATE: the module clock is off (FULL); QSPI_Init or QSPI_SetLines failed and events is not 0.
 * HW: the enables do not read back.
 * Caller: the way to silence QSPI_EVENT_TX_THRESHOLD and QSPI_EVENT_RX_THRESHOLD, which are levels:
 * switch TX_THRESHOLD on when there are words to send and off when no word is left to send, and
 * before QSPI_Disable. May be called in the interrupt handler. It is a read-modify-write of
 * FIFOCTL, for UNIT of CTL: mask the interrupt line in the thread around QSPI_SetLines and
 * QSPI_SetInterrupts, and, when the handler changes UNIT, around QSPI_Enable and QSPI_Disable. A
 * flag that is already set raises its interrupt at once. Not between QSPI_Init and SPL_OK of
 * QSPI_Enable: the FIFO reset may still run. At FAST it can answer OK while the module clock is
 * off, and the old enables are back with the clock. The TRM asks for a disabled controller; the
 * enable bits alone are measured to work while it runs (QSPI-16..18). */
/* Level: PARAM[r] STATE[r] HW[r] */
SPL_Status QSPI_SetInterrupts(QSPI_T *qspi, uint32_t events);

/* Select line: 1 active (low), 0 inactive.
 * PARAM: qspi is not QSPI0 or QSPI1, active is above 1.
 * STATE: the module clock is off (FULL); active = 1 after a failed QSPI_Init or
 * QSPI_SetLines.
 * BUSY: a transfer is running; nothing written.
 * Caller: release it on every error path too. */
/* Level: PARAM[r] STATE[r] BUSY[r] */
SPL_Status QSPI_SetSelect(QSPI_T *qspi, uint32_t active);

/* Sets which directions request the PDMA (QSPI_DMA_TX | QSPI_DMA_RX, or QSPI_DMA_NONE), both in one
 * write (a full duplex master must not start RX before TX).
 * PARAM: qspi is not QSPI0 or QSPI1, requests has other bits.
 * STATE: the module clock is off (FULL); QSPI_Init or QSPI_SetLines failed and requests is not
 * QSPI_DMA_NONE; master: RX alone to both, or both to RX alone (TRM PDMACTL notes 1 and 2). Go
 * through QSPI_DMA_NONE or QSPI_DMA_TX. Nothing written.
 * HW: the enables do not read back.
 * Caller: set up and start the PDMA channel first; its item width must hold dataBits. To receive,
 * both directions are needed: the transmit channel makes the clocks. The two PDMA channels have
 * the same item count: a shorter RX count overruns the receive FIFO, a shorter TX count leaves the
 * RX channel waiting. */
/* Level: PARAM[r] STATE[r] HW[r] */
SPL_Status QSPI_DmaConfig(QSPI_T *qspi, uint32_t requests);

#ifdef __cplusplus
}
#endif

#endif /* M460_QSPI_H */
