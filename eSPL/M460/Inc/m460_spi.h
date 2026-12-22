#ifndef M460_SPI_H
#define M460_SPI_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* SPI driver, SPI0..SPI10 as SPI master or slave (TRM M463/M467 Rev 1.03 section 6.27,
 * Docs/v0.1_SPI_CONTRACT.md). QSPI has its own registers and is not handled here.
 *
 * Bring-up: module clock and kernel clock (CLK), pins (SYS), then
 *   SPI_StructInit -> SPI_Init -> SPI_DmaConfig (optional) -> SPI_Enable (poll while SPL_BUSY)
 * Change of configuration or recovery from an overrun:
 *   SPI_Disable (poll) -> SPI_ResetFifo or SPI_Init -> SPI_DmaConfig -> SPI_Enable (poll)
 * Not in v0.1: I2S, half duplex, receive-only master, byte reorder, dual / quad.
 *
 * Caller duties: the kernel clock must not be faster than HCLK (TRM 6.27.5). As slave the
 * kernel clock samples the bus: select active to first clock edge and select inactive time both
 * need at least 3 kernel clocks.
 * Transfers: the driver moves words, it knows no device commands. A command made of several phases
 * (command, address, data) keeps the select active over all of them: SPI_SELECT_ACTIVE_* with
 * SPI_SetSelect around the whole command, not SPI_SELECT_AUTO. Full duplex: one word is received
 * per word sent; the caller reads (or discards) every received word, and empties the receive FIFO
 * (SPI_ResetFifo or SPI_Read until BUSY) before a read phase whose words matter.
 *
 * Check level: instance, NULL and module clock checks are FULL only. The configuration values, flag
 * masks, the order of SPI_Init / SPI_Enable and the FIFO state are checked at every level.
 *
 * Concurrency: SPI_Read, SPI_Write, SPI_ReadFlags and SPI_ClearFlags (one store) are safe in an
 * interrupt handler while the thread uses the other direction, SPI_SetInterrupts as described
 * there. Everything else: one context. */

#define SPI_ROLE_MASTER 0U
#define SPI_ROLE_SLAVE 1U

/* Idle level of the clock and sampling edge (CPOL / CPHA). */
#define SPI_CLOCK_MODE_0 0U /* idle low, sample on the rising edge */
#define SPI_CLOCK_MODE_1 1U /* idle low, sample on the falling edge */
#define SPI_CLOCK_MODE_2 2U /* idle high, sample on the falling edge */
#define SPI_CLOCK_MODE_3 3U /* idle high, sample on the rising edge */

#define SPI_ORDER_MSB_FIRST 0U
#define SPI_ORDER_LSB_FIRST 1U

/* Slave select. NONE: 3-wire slave without select line; nothing resynchronises the bit counter
 * after a disturbed clock, so prefer a select line. AUTO: master only, the controller drives the
 * line around each word (needs suspendClocks of at least 3 to go inactive between words). */
#define SPI_SELECT_ACTIVE_LOW 0U
#define SPI_SELECT_ACTIVE_HIGH 1U
#define SPI_SELECT_AUTO_LOW 2U
#define SPI_SELECT_AUTO_HIGH 3U
#define SPI_SELECT_NONE 4U

#define SPI_CLOCK_DIVIDER_MAX 512U

/* Flags of SPI_ReadFlags (SPIx_STATUS bits). The EVENT flags stay until SPI_ClearFlags. */
#define SPI_EVENT_UNIT SPI_STATUS_UNITIF_Msk             /* one word transferred */
#define SPI_EVENT_SELECT_ACTIVE SPI_STATUS_SSACTIF_Msk   /* slave: select became active */
#define SPI_EVENT_SELECT_INACTIVE SPI_STATUS_SSINAIF_Msk /* slave: select became inactive */
#define SPI_EVENT_BIT_COUNT SPI_STATUS_SLVBEIF_Msk       /* slave: select ended inside a word */
#define SPI_EVENT_UNDERRUN SPI_STATUS_SLVURIF_Msk        /* slave: frame with TX underflow ended */
#define SPI_EVENT_RX_OVERRUN SPI_STATUS_RXOVIF_Msk       /* receive FIFO was full: words lost */
#define SPI_EVENT_RX_TIMEOUT SPI_STATUS_RXTOIF_Msk       /* unread data for 64 / 576 clocks */
#define SPI_EVENT_TX_UNDERFLOW SPI_STATUS_TXUFIF_Msk     /* slave: nothing to transmit */
#define SPI_EVENTS_CLEARABLE                                                                       \
    (SPI_EVENT_UNIT | SPI_EVENT_SELECT_ACTIVE | SPI_EVENT_SELECT_INACTIVE | SPI_EVENT_BIT_COUNT |  \
     SPI_EVENT_UNDERRUN | SPI_EVENT_RX_OVERRUN | SPI_EVENT_RX_TIMEOUT | SPI_EVENT_TX_UNDERFLOW)
#define SPI_EVENT_RX_THRESHOLD SPI_STATUS_RXTHIF_Msk /* more than rxThreshold words waiting */
#define SPI_EVENT_TX_THRESHOLD SPI_STATUS_TXTHIF_Msk /* at most txThreshold words waiting */
#define SPI_EVENTS_ALL (SPI_EVENTS_CLEARABLE | SPI_EVENT_RX_THRESHOLD | SPI_EVENT_TX_THRESHOLD)
#define SPI_STATE_BUSY SPI_STATUS_BUSY_Msk           /* transfer running */
#define SPI_STATE_SELECT_LEVEL SPI_STATUS_SSLINE_Msk /* slave: level of the select pin */
#define SPI_STATE_RX_EMPTY SPI_STATUS_RXEMPTY_Msk
#define SPI_STATE_RX_FULL SPI_STATUS_RXFULL_Msk
#define SPI_STATE_TX_EMPTY SPI_STATUS_TXEMPTY_Msk
#define SPI_STATE_TX_FULL SPI_STATUS_TXFULL_Msk

#define SPI_DMA_NONE 0U
#define SPI_DMA_TX SPI_PDMACTL_TXPDMAEN_Msk
#define SPI_DMA_RX SPI_PDMACTL_RXPDMAEN_Msk

typedef struct
{
    uint32_t role;          /* SPI_ROLE_* */
    uint32_t clockMode;     /* SPI_CLOCK_MODE_* */
    uint32_t dataBits;      /* 4..32 bits per word */
    uint32_t order;         /* SPI_ORDER_* */
    uint32_t select;        /* SPI_SELECT_*; AUTO only master, NONE only slave */
    uint32_t clockDivider;  /* master: bus clock = kernel clock / 1..512; slave: 1 */
    uint32_t suspendClocks; /* master: n + 0.5 clocks between two words, 0..15 */
    uint32_t rxThreshold;   /* 0..7, above 16 data bits 0..3 (FIFO has 8 or 4 levels) */
    uint32_t txThreshold;   /* 0..7, above 16 data bits 0..3 */
    uint32_t interrupts;    /* SPI_EVENT_* that raise the interrupt, see SPI_SetInterrupts */
} SPI_InitTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* Fills cfg: master, mode 0, 8 bits, MSB first, select active low under program control, slowest
 * clock (divider 512), suspend 3, thresholds 0, no interrupt.
 * PARAM: cfg is NULL.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status SPI_StructInit(SPI_InitTypeDef *cfg);

/* Writes the configuration, clears the event flags, switches the PDMA requests off and starts a
 * reset of both FIFOs. The controller stays disabled.
 * PARAM: spi is not SPI0..SPI10, cfg is NULL (FULL); a configuration value is not allowed.
 * STATE: the module clock is off (FULL); the controller is enabled (SPI_Disable first).
 * BUSY: a disable is still in progress.
 * HW: a register does not read back.
 * State on failure: nothing written. HW: disabled, select line inactive (its polarity is kept),
 * interrupts off; SPI_Enable, SPI_ResetFifo, SPI_Write, SPI_SetSelect(1), SPI_SetInterrupts with an
 * event and PDMA requests answer STATE until SPI_Init succeeds (not when CTL itself does not take
 * the write; a SSCTL that takes no write keeps its old polarity too). The unit is then a disabled
 * master, as after a chip reset, also when a slave was wanted: where another master drives SS and
 * CLK, give the pins back to GPIO input before the next attempt. Caller: the controller is in SPI
 * mode (reset state), not I2S. Interrupts are not checked against role and select: SELECT_ACTIVE,
 * SELECT_INACTIVE, BIT_COUNT and UNDERRUN come only in a slave with a select line, TX_UNDERFLOW
 * only in a slave (there the FIFO reset itself can set it, TRM p. 1507). TX_THRESHOLD is a level
 * and true while the FIFO is empty: it raises no interrupt before SPI_Enable (HW-081), after it the
 * interrupt repeats until words are written or SPI_SetInterrupts switches it off. Leave it out here
 * and switch it on with SPI_SetInterrupts when there are words to send. */
/* Level: PARAM[F,r] STATE[r] HW[r] BUSY[r] */
SPL_Status SPI_Init(SPI_T *spi, const SPI_InitTypeDef *cfg);

/* Clears the event flags and enables the controller. A master starts when SPI_Write or the PDMA
 * supplies a word.
 * PARAM: spi is not SPI0..SPI10 (FULL).
 * STATE: the module clock is off (FULL); SPI_Init failed (every level; after a chip reset the
 * missing SPI_Init is not seen).
 * BUSY: the FIFO reset is still in progress, or the last SPI_Disable has not ended (SPIENSTS);
 * nothing written, call again.
 * HW: the enable bit does not read back.
 * Caller: bound the polling (a stopped kernel clock keeps the reset pending for ever). */
/* Level: STATE[r] HW[r] BUSY[r] */
SPL_Status SPI_Enable(SPI_T *spi);

/* Switches the PDMA requests and the controller off.
 * PARAM: spi is not SPI0..SPI10 (FULL).
 * STATE: the module clock is off (FULL).
 * BUSY: a master still transfers (nothing written), or the disable is in progress; call again.
 * A slave is switched off at once, also inside a word: that word is lost (D-SPI-4).
 * Caller: bound the polling. Words in the FIFOs stay until SPI_ResetFifo or SPI_Init. */
/* Level: BUSY[r] */
SPL_Status SPI_Disable(SPI_T *spi);

/* Starts a reset of both FIFOs, the shift registers and the bit counter.
 * PARAM: spi is not SPI0..SPI10.
 * STATE: the module clock is off (FULL); the controller is enabled or SPI_Init failed (every
 * level).
 * BUSY: a disable is still in progress.
 * Caller: read waiting data before. */
/* Level: STATE[r] BUSY[r] */
SPL_Status SPI_ResetFifo(SPI_T *spi);

/* Puts one word into the transmit FIFO. A slave fills it right after SPI_Enable, before the master
 * selects it.
 * PARAM: spi is not SPI0..SPI10 (FULL).
 * STATE: the module clock is off (FULL); not enabled (the chip drops every word then, HW-075).
 * BUSY: FIFO full; nothing written.
 * Caller: not while the PDMA serves this direction. */
/* Level: STATE[r] BUSY[r] */
SPL_Status SPI_Write(SPI_T *spi, uint32_t data);

/* *data = oldest received word, right-aligned.
 * PARAM: spi is not SPI0..SPI10, data is NULL (FULL).
 * STATE: the module clock is off (FULL).
 * BUSY: FIFO empty; *data not changed.
 * Caller: not while the PDMA serves this direction. */
/* Level: PARAM[F] BUSY[r] */
SPL_Status SPI_Read(SPI_T *spi, uint32_t *data);

/* *flags = SPI_EVENT_* and SPI_STATE_* bits. No side effect.
 * PARAM: spi is not SPI0..SPI10, flags is NULL (FULL).
 * STATE: the module clock is off (FULL).
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status SPI_ReadFlags(SPI_T *spi, uint32_t *flags);

/* Clears event flags; others are not touched.
 * PARAM: spi is not SPI0..SPI10 (FULL); flags is empty or not inside SPI_EVENTS_CLEARABLE.
 * STATE: the module clock is off (FULL).
 * Caller: after RX_OVERRUN or BIT_COUNT the data of the frame is not complete. */
/* Level: PARAM[r] */
SPL_Status SPI_ClearFlags(SPI_T *spi, uint32_t flags);

/* Sets which events raise the interrupt: the whole list, SPI_EVENT_* or 0; the configuration, a
 * running transfer and the flags are not touched. Allowed while the controller is enabled.
 * PARAM: spi is not SPI0..SPI10 (FULL); events has other bits.
 * STATE: the module clock is off (FULL); SPI_Init failed and events is not 0.
 * HW: the enables do not read back.
 * Caller: the way to silence SPI_EVENT_TX_THRESHOLD and SPI_EVENT_RX_THRESHOLD, which are levels:
 * switch TX_THRESHOLD on when there are words to send and off when none is left. May be called in
 * the interrupt handler. It is a read-modify-write of FIFOCTL, for the select events of SSCTL, for
 * UNIT of CTL: mask the interrupt line in the thread around SPI_ResetFifo and SPI_SetInterrupts,
 * and, when the handler changes the select events or UNIT, around SPI_SetSelect, SPI_Enable and
 * SPI_Disable. A flag that is already set raises its interrupt at once. Not between SPI_Init or
 * SPI_ResetFifo and SPL_OK of SPI_Enable: the FIFO reset may still run. At FAST it can answer OK
 * while the module clock is off, and the old enables are back with the clock. The TRM asks for a
 * disabled controller; the enable bits alone are measured to work while it runs (SPI-19..21). */
/* Level: PARAM[r] STATE[r] HW[r] */
SPL_Status SPI_SetInterrupts(SPI_T *spi, uint32_t events);

/* Master with program controlled select: 1 makes the select line active, 0 inactive.
 * PARAM: spi is not SPI0..SPI10 (FULL); active is above 1.
 * STATE: the module clock is off (FULL); slave, automatic select, or active = 1 after a failed
 * SPI_Init (every level).
 * BUSY: a transfer is running; nothing written.
 * Caller: none */
/* Level: PARAM[r] STATE[r] BUSY[r] */
SPL_Status SPI_SetSelect(SPI_T *spi, uint32_t active);

/* Sets which directions request the PDMA (SPI_DMA_TX | SPI_DMA_RX, or SPI_DMA_NONE), both in one
 * write (a full duplex master must not start RX before TX).
 * PARAM: spi is not SPI0..SPI10, requests has other bits.
 * STATE: the module clock is off (FULL); SPI_Init failed and requests is not SPI_DMA_NONE;
 * master: RX alone to both, or both to RX alone (TRM PDMACTL notes 1 and 2: RX is not enabled
 * before TX, TX is not disabled before RX). Go through SPI_DMA_NONE or SPI_DMA_TX. Nothing written.
 * HW: the enables do not read back.
 * Caller: set up and start the PDMA channel first; its item width must hold dataBits. With both
 * directions the two PDMA channels have the same item count: a shorter RX count overruns the
 * receive FIFO, a shorter TX count leaves the RX channel waiting. */
/* Level: PARAM[r] STATE[r] HW[r] */
SPL_Status SPI_DmaConfig(SPI_T *spi, uint32_t requests);

#ifdef __cplusplus
}
#endif

#endif /* M460_SPI_H */
