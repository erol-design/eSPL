#ifndef M460_USPI_H
#define M460_USPI_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* USCI0 as SPI (TRM M463/M467 Rev 1.03 sections 6.19 and 6.21, Docs/v0.1_USPI_CONTRACT.md).
 *
 * One more SPI port on the universal serial interface: master or slave, 4 to 16 bits, four clock
 * modes, full duplex or one bidirectional data line, PDMA. Buffers: 1 word to send, 2 received
 * words. The same hardware is used by UUART and UI2C: only one protocol at a time, Init refuses
 * while another one is active. Not in v0.1: slave time-out, inverted data, wake-up by the select
 * line.
 *
 * No waits: USPI_TryWrite / USPI_TryRead return SPL_WOULD_BLOCK; the caller owns the time bound.
 *
 * Caller duties: module clock on (CLK_PERIPH_USCI0); pin functions after USPI_Init: USCI0_CLK,
 * USCI0_CTL0 select, USCI0_DAT0 MOSI (or the single data line), USCI0_DAT1 MISO; NVIC and the
 * handler USCI0_IRQHandler. A flag is set with its interrupt off too: the handler looks only at the
 * events it has enabled. The chip manual gives the pins before the protocol is selected; after
 * USPI_Init the clock and select pins do not show a level of the old protocol. Before a read
 * phase whose words matter, read the receive buffer empty (USPI_TryRead until SPL_WOULD_BLOCK):
 * words left over from an earlier or a failed transfer come first. A transfer is finished when the
 * last received word was read (or the receiving PDMA channel is done), not when the last word was
 * written: USPI_Disable or the select going inactive before that cuts it.
 *
 * Check level: values, flag masks and "the SPI protocol is active" at every level: without it the
 * registers belong to nobody or to another protocol, so reads and clears answer STATE too. FULL
 * only (caller duty at FAST): the instance, NULL pointers, module clock.
 *
 * Concurrency: one owner. USPI_SetSelect is a read-modify-write of a register that nothing else
 * changes while the protocol runs. */

#define USPI_ROLE_MASTER 0U
#define USPI_ROLE_SLAVE 1U

#define USPI_CLOCK_MODE_0 0U /* idle low, sample on the rising edge */
#define USPI_CLOCK_MODE_1 1U /* idle low, sample on the falling edge */
#define USPI_CLOCK_MODE_2 2U /* idle high, sample on the falling edge */
#define USPI_CLOCK_MODE_3 3U /* idle high, sample on the rising edge */

#define USPI_ORDER_MSB_FIRST 0U
#define USPI_ORDER_LSB_FIRST 1U

/* Select line. AUTO (master): the hardware drives it around the words; it stays active from word to
 * word only below 3 suspend clocks and while the send buffer is filled in time. NONE (slave): no
 * select line, nothing resynchronises the bit counter after a disturbed clock. */
#define USPI_SELECT_ACTIVE_LOW 0U
#define USPI_SELECT_ACTIVE_HIGH 1U
#define USPI_SELECT_AUTO_LOW 2U
#define USPI_SELECT_AUTO_HIGH 3U
#define USPI_SELECT_NONE 4U

/* Flags of USPI_ReadStatus. */
#define USPI_FLAG_TX_START (1U << 1) /* a word has moved to the shift register */
#define USPI_FLAG_TX_END (1U << 2)   /* last bit of a word begins */
#define USPI_FLAG_RX_START (1U << 3)
#define USPI_FLAG_RX_END (1U << 4)          /* a word was received */
#define USPI_FLAG_BIT_COUNT (1U << 6)       /* slave: the select line ended inside a word */
#define USPI_FLAG_SELECT_INACTIVE (1U << 8) /* slave: the select line became inactive */
#define USPI_FLAG_SELECT_ACTIVE (1U << 9)   /* slave: the select line became active */
#define USPI_FLAG_SELECT_LEVEL (1U << 16)   /* level of the select pin, slave */
#define USPI_FLAG_BUSY (1U << 17)           /* level: a transfer runs, or a word waits */
#define USPI_FLAG_RX_EMPTY (1U << 20)       /* level */
#define USPI_FLAG_RX_FULL (1U << 21)        /* level */
#define USPI_FLAG_RX_OVERFLOW (1U << 23)    /* a received word was lost */
#define USPI_FLAG_TX_EMPTY (1U << 28)       /* level: the send buffer takes a word */
#define USPI_FLAG_TX_FULL (1U << 29)        /* level */
#define USPI_FLAG_TX_UNDERFLOW (1U << 31)   /* slave: no word to send in time */

/* What USPI_ClearFlags accepts, and the flags that can raise an interrupt. */
#define USPI_FLAGS_CLEARABLE                                                                       \
    (USPI_FLAG_TX_START | USPI_FLAG_TX_END | USPI_FLAG_RX_START | USPI_FLAG_RX_END |               \
     USPI_FLAG_BIT_COUNT | USPI_FLAG_SELECT_INACTIVE | USPI_FLAG_SELECT_ACTIVE |                   \
     USPI_FLAG_RX_OVERFLOW | USPI_FLAG_TX_UNDERFLOW)
#define USPI_EVENTS_ALL USPI_FLAGS_CLEARABLE
/* Events that only a slave can get. */
#define USPI_EVENTS_SLAVE                                                                          \
    (USPI_FLAG_BIT_COUNT | USPI_FLAG_SELECT_INACTIVE | USPI_FLAG_SELECT_ACTIVE |                   \
     USPI_FLAG_TX_UNDERFLOW)

#define USPI_DMA_TX (1U << 1)
#define USPI_DMA_RX (1U << 2)

#define USPI_CLOCK_DIVIDER_MAX 2048U

typedef struct
{
    uint32_t role;          /* USPI_ROLE_* */
    uint32_t clockMode;     /* USPI_CLOCK_MODE_* */
    uint32_t dataBits;      /* 4..16 */
    uint32_t order;         /* USPI_ORDER_* */
    uint32_t select;        /* USPI_SELECT_*; AUTO only master, NONE only slave */
    uint32_t oneLine;       /* 1: one data line for both directions on MOSI, else 0 */
    uint32_t clockDivider;  /* master: bus clock = PCLK0 / 2..2048, even; slave: not used */
    uint32_t suspendClocks; /* master: n + 0.5 clocks between two words, 0..15 */
    uint32_t interrupts;    /* events, 0 = none */
} USPI_InitTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* *cfg = master, mode 0, 8 bits, MSB first, select active low by USPI_SetSelect, full duplex,
 * slowest clock, 3.5 clocks between words, no interrupt.
 * PARAM: cfg is NULL.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status USPI_StructInit(USPI_InitTypeDef *cfg);

/* *divider = smallest allowed divider whose bus clock is not above maxHz. Pure calculation.
 * PARAM: divider is NULL; pclkHz or maxHz is 0; even the largest divider is too fast.
 * Caller: pclkHz true. */
/* Level: PARAM[F,r] */
SPL_Status USPI_CalcDivider(uint32_t pclkHz, uint32_t maxHz, uint32_t *divider);

/* Takes USCI0 for the SPI protocol and leaves it ready, select inactive, clock at its idle level.
 * Write order: protocol; interrupts, PDMA, wake-up off; clock; inputs; word format; both buffers
 * emptied; protocol enabled; read-back; flags cleared; interrupts.
 * PARAM: uspi is not USPI0; cfg is NULL; a field is out of its range; AUTO select for a slave or
 * NONE for a master; an odd divider; a USPI_EVENTS_SLAVE event for a master; BIT_COUNT,
 * SELECT_INACTIVE or SELECT_ACTIVE for a slave with NONE (they never come, HW-072).
 * STATE: module clock off (FULL); USCI0 is in use, by this or another protocol.
 * HW: a register does not read back as written.
 * State on failure: PARAM / STATE: nothing written. HW: USCI0 without a protocol, interrupts off;
 * every function but USPI_Init and USPI_Disable answers STATE at every level until USPI_Init
 * succeeds.
 * Recovery: STATE: USPI_Disable (or the Disable of the other protocol) first. HW: call again; a
 * second SPL_ERR_HW is a hardware fault.
 * Caller: bus clock allowed for both sides; a slave needs PCLK0 above 5 times the bus clock. */
/* Level: PARAM[F,r] STATE[r] HW[r] */
SPL_Status USPI_Init(USPI_T *uspi, const USPI_InitTypeDef *cfg);

/* Interrupts off, PDMA requests off, protocol switched off.
 * PARAM: uspi is not USPI0.
 * STATE: module clock off (FULL); USCI0 runs another protocol: it is left alone.
 * BUSY: master: a word is moving or waiting. A slave is stopped at once.
 * State on failure: nothing written.
 * Caller: pins to another function first when the bus must not see the lines change. */
/* Level: STATE[r] BUSY[r] */
SPL_Status USPI_Disable(USPI_T *uspi);

/* Master with a select line driven by software: 1 = selected, 0 = not.
 * PARAM: uspi is not USPI0; active above 1.
 * STATE: module clock off (FULL); the SPI protocol is not active; slave, or automatic select.
 * BUSY: a word is moving or waiting; nothing written.
 * State on failure: nothing written.
 * Caller: setup and hold times of the selected device. */
/* Level: PARAM[r] STATE[r] BUSY[r] */
SPL_Status USPI_SetSelect(USPI_T *uspi, uint32_t active);

/* Puts one word in the send buffer, right aligned. A master starts at once; a slave sends it with
 * the next word of the master. With one data line this word is sent.
 * PARAM: uspi is not USPI0; data above 16 bits.
 * STATE: module clock off (FULL); the SPI protocol is not active.
 * WOULD_BLOCK: the buffer is full; nothing written.
 * Caller: a slave has the first word in the buffer before it is selected. Modes 0 and 2: the next
 * word before the last clock edge of the current one, else the master receives a word of 0 bits. */
/* Level: PARAM[r] STATE[r] WOULD_BLOCK[r] */
SPL_Status USPI_TryWrite(USPI_T *uspi, uint32_t data);

/* One data line: queues the reception of one word; a master clocks it in.
 * PARAM: uspi is not USPI0.
 * STATE: module clock off (FULL); the SPI protocol is not active; full duplex: there every written
 * word receives one.
 * WOULD_BLOCK: the buffer is full; nothing written.
 * Caller: the other side must not drive the line before this word: the pin turns round with the
 * word, not with the call (HW-065). */
/* Level: STATE[r] WOULD_BLOCK[r] */
SPL_Status USPI_TryRequest(USPI_T *uspi);

/* Takes the oldest received word, right aligned.
 * PARAM: uspi is not USPI0; data is NULL.
 * STATE: module clock off (FULL); the SPI protocol is not active.
 * WOULD_BLOCK: no word received.
 * State on failure: *data unchanged.
 * Caller: full duplex: one word is received for each word sent; read it even when it is not wanted,
 * else the third one is lost (USPI_FLAG_RX_OVERFLOW). */
/* Level: PARAM[F] STATE[r] WOULD_BLOCK[r] */
SPL_Status USPI_TryRead(USPI_T *uspi, uint32_t *data);

/* *flags = USPI_FLAG_*, no side effect.
 * PARAM: uspi is not USPI0; flags is NULL.
 * STATE: module clock off (FULL); the SPI protocol is not active.
 * Caller: none */
/* Level: PARAM[F] STATE[r] */
SPL_Status USPI_ReadStatus(USPI_T *uspi, uint32_t *flags);

/* Clears the given flags by direct writes of the mask, read back as barrier.
 * PARAM: uspi is not USPI0; flags is 0 or has a bit outside USPI_FLAGS_CLEARABLE.
 * STATE: module clock off (FULL); the SPI protocol is not active.
 * Caller: clear only the flags that were read and handled. */
/* Level: PARAM[r] STATE[r] */
SPL_Status USPI_ClearFlags(USPI_T *uspi, uint32_t flags);

/* Sets the interrupts to exactly these events, 0 switches all off.
 * PARAM: uspi is not USPI0; events has a bit outside USPI_EVENTS_ALL.
 * STATE: module clock off (FULL); the SPI protocol is not active; a USPI_EVENTS_SLAVE event for a
 * master; BIT_COUNT, SELECT_INACTIVE or SELECT_ACTIVE for a slave without a select line.
 * Caller: not while the handler calls it too (three registers). A flag that is already set raises
 * its interrupt at once: clear the old ones first (USPI_ClearFlags). */
/* Level: PARAM[r] STATE[r] */
SPL_Status USPI_SetInterrupts(USPI_T *uspi, uint32_t events);

/* Switches the PDMA requests to exactly USPI_DMA_TX | USPI_DMA_RX, 0 switches both off.
 * PARAM: uspi is not USPI0; requests has another bit.
 * STATE: module clock off (FULL); the SPI protocol is not active.
 * Caller: start the PDMA channels first, the receiving one before the sending one: request lines
 * PDMA_REQUEST_USCI0_TX / _RX, peripheral address USPI_T.TXDAT / RXDAT, items of 8 bits up to 8
 * data bits, else 16 bits. Both channels get the same number of items.
 * With oneLine = 1 a word to receive is asked for by bit 16 of TXDAT (USPI_TryRequest); an 8 or
 * 16 bit PDMA item cannot carry it (external review M460-029). There, PDMA TX only sends; the
 * read requests come from the CPU (USPI_TryRequest) and PDMA RX may take the words. */
/* Level: PARAM[r] STATE[r] */
SPL_Status USPI_DmaConfig(USPI_T *uspi, uint32_t requests);

#ifdef __cplusplus
}
#endif

#endif /* M460_USPI_H */
