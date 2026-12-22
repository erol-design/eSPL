#ifndef M460_SPIM_H
#define M460_SPIM_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* SPIM driver: serial memory controller with DMA and a memory mapped read window (TRM M463/M467
 * Rev 1.03 section 6.29, Docs/v0.1_SPIM_CONTRACT.md). The driver moves bytes; what they mean to the
 * memory (identification, write enable, busy status, erase, quad enable) is the duty of the caller,
 * so nothing is ever written to the memory that the caller did not ask for.
 *
 * Bring-up: module clock (CLK), pins (SYS), SPIM_StructInit -> SPIM_Init.
 * Command:  SPIM_Select(1) -> SPIM_SendStart / SPIM_ReceiveStart, each polled with SPIM_Poll
 *           -> SPIM_GetReceived -> SPIM_Select(0)
 * Block:    SPIM_DmaReadStart / SPIM_DmaWriteStart -> SPIM_Poll; command, address and select line
 *           are made by the controller.
 * Mapped:   SPIM_MapEnter -> read at SPIM_MAP_BASE -> 250 bus clocks pause -> SPIM_MapExit
 * Not in v0.1: interrupt, cipher, DTR commands, continuous read, burst wrap, own dummy cycles.
 *
 * Check level: the module clock check is FULL only; values, alignment, page limit and the order of
 * the calls are checked at every level.
 *
 * Concurrency: one context. No function waits. */

/* First address of the memory mapped read window, 32 Mbyte: directly behind the internal flash (TRM
 * table 6.29-2; the address in the text of SPIM_CTL0.OPMODE is wrong). Parts with 512 Kbyte flash
 * have it at 0x00080000. */
#define SPIM_MAP_BASE 0x00100000U

#define SPIM_PAGE_BYTES 256U    /* longest block of SPIM_DmaWriteStart, never across a page */
#define SPIM_FRAME_BYTES 16U    /* longest SPIM_SendStart / SPIM_ReceiveStart */
#define SPIM_DIVIDER_MAX 65535U /* bus clock = HCLK / (2 * divider) */
#define SPIM_DESELECT_MIN 8U
#define SPIM_DESELECT_MAX 31U

/* Read commands of DMA and mapped mode: number of lines for command, address, data. */
#define SPIM_READ 0x03U           /* 1-1-1 */
#define SPIM_READ_FAST 0x0BU      /* 1-1-1, 8 dummy clocks */
#define SPIM_READ_DUAL_OUT 0x3BU  /* 1-1-2, 8 dummy clocks */
#define SPIM_READ_DUAL_IO 0xBBU   /* 1-2-2, mode bits */
#define SPIM_READ_QUAD_IO 0xEBU   /* 1-4-4, mode bits, 4 dummy clocks */
#define SPIM_READ_QUAD_WORD 0xE7U /* 1-4-4, mode bits, 2 dummy clocks */

/* Write commands of DMA. */
#define SPIM_WRITE 0x02U           /* 1-1-1 */
#define SPIM_WRITE_QUAD_DATA 0x32U /* 1-1-4 */
#define SPIM_WRITE_QUAD_IO 0x38U   /* 1-4-4 */
#define SPIM_WRITE_QUAD_ALL 0x40U  /* 1-4-4, flow TYPE_3 of the TRM */

typedef struct
{
    uint32_t divider;      /* 1..SPIM_DIVIDER_MAX */
    uint32_t rxDelay;      /* 0..7: sampling later by so many bus clocks */
    uint32_t rxFalling;    /* 1: sample on the falling edge */
    uint32_t addressBytes; /* 3 or 4, DMA and mapped mode */
    uint32_t deselect;     /* SPIM_DESELECT_MIN..MAX: select high time, HCLK clocks (+1, cache +4),
                            * in the mapped window and between DMA writes (RXCLKDLY.DWDELSEL) */
    uint32_t cache;        /* 1: 16 Kbyte cache for the mapped window */
} SPIM_InitTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* Fills cfg: divider 8, no delay, rising edge, 3 address bytes, deselect 18, cache off.
 * PARAM: cfg is NULL.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status SPIM_StructInit(SPIM_InitTypeDef *cfg);

/* Writes the whole configuration; select line inactive (high), cipher off, mapped window off.
 * PARAM: cfg is NULL (FULL); a value is out of range.
 * STATE: the module clock is off.
 * BUSY: a transfer is in progress; nothing written.
 * HW: CTL0, CTL1, RXCLKDLY, DMMCTL.DESELTIM or the dummy-cycle bits of CTL2 do not read back.
 * State on failure: PARAM, STATE and BUSY write nothing. HW: the select line is inactive and every
 * function except SPIM_Poll, SPIM_Init and SPIM_MapExit answers STATE (not when CTL1 itself does
 * not take the write). When the mapped window was open and CTL0 did not take the write, the window
 * is still open and drives the select line; reads through it run with the new divider and delays.
 * Then SPIM_MapExit, and SPIM_Init again: the other functions answer STATE while it is open only.
 * Caller: the bus clock allowed for the memory and its commands; again after a change of HCLK. When
 * the mapped window was in use: the pause of SPIM_MapExit. */
/* Level: PARAM[F,r] STATE[r] HW[r] BUSY[r] */
SPL_Status SPIM_Init(const SPIM_InitTypeDef *cfg);

/* SPL_OK: idle, the last transfer is finished.
 * STATE: the module clock is off.
 * BUSY: a transfer is in progress.
 * Caller: bound the polling. The controller reports no error: check the memory itself. The way out
 * of a transfer that never ends is SYS_ResetPeripheral(SYS_RESET_SPIM), then SPIM_Init. */
/* Level: STATE[F] BUSY[r] */
SPL_Status SPIM_Poll(void);

/* Select line for single commands: 1 active (low), 0 inactive.
 * PARAM: active is not 0 or 1.
 * STATE: the module clock is off (FULL); SPIM_Init missing or failed; the mapped window is open.
 * BUSY: a transfer is in progress.
 * Caller: inactive before SPIM_DmaReadStart, SPIM_DmaWriteStart and SPIM_MapEnter. */
/* Level: PARAM[r] STATE[F,r] BUSY[r] */
SPL_Status SPIM_Select(uint32_t active);

/* Sends 1, 2, 3, 4, 8, 12 or 16 bytes, data[0] first, on 1, 2 or 4 lines.
 * PARAM: data is NULL (FULL); count or lines is another number.
 * STATE: as SPIM_Select.
 * BUSY: a transfer is in progress; nothing written.
 * Caller: select line; the data are copied, the buffer is free at once. Poll before the next call.
 */
/* Level: PARAM[F,r] STATE[F,r] BUSY[r] */
SPL_Status SPIM_SendStart(const uint8_t *data, uint32_t count, uint32_t lines);

/* Clocks 1, 2, 3, 4, 8, 12 or 16 bytes in on 1, 2 or 4 lines.
 * PARAM: count or lines is another number.
 * STATE: as SPIM_Select.
 * BUSY: a transfer is in progress; nothing written.
 * Caller: select line; then SPIM_GetReceived with the same count. */
/* Level: PARAM[r] STATE[F,r] BUSY[r] */
SPL_Status SPIM_ReceiveStart(uint32_t count, uint32_t lines);

/* Copies the bytes of the last SPIM_ReceiveStart, first received byte to data[0].
 * PARAM: data is NULL (FULL); count is not the count of the last transfer.
 * STATE: as SPIM_Select; the last transfer was a SPIM_SendStart.
 * BUSY: a transfer is in progress; data is not changed.
 * Caller: none */
/* Level: PARAM[F,r] STATE[F,r] BUSY[r] */
SPL_Status SPIM_GetReceived(uint8_t *data, uint32_t count);

/* Reads length bytes from address of the memory into SRAM by DMA.
 * PARAM: command is not SPIM_READ*; address, sramAddress or length is not a multiple of 4; length
 * is 0 or above 0xFFFFFC; the buffer is not inside SRAM; the block ends above the address range.
 * STATE: as SPIM_Select; the select line is active.
 * BUSY: a transfer is in progress; nothing written.
 * Caller: sramAddress belongs to the controller until SPIM_Poll gives SPL_OK; the memory is ready
 * and knows the command (quad commands need its quad enable setting). */
/* Level: PARAM[r] STATE[F,r] BUSY[r] */
SPL_Status SPIM_DmaReadStart(uint32_t command, uint32_t address, uint32_t sramAddress,
                             uint32_t length);

/* Writes length bytes from SRAM to one page of the memory by DMA.
 * PARAM: as SPIM_DmaReadStart with SPIM_WRITE*; the block crosses a limit of SPIM_PAGE_BYTES.
 * STATE: as SPIM_DmaReadStart.
 * BUSY: a transfer is in progress; nothing written.
 * Caller: as SPIM_DmaReadStart. A flash memory needs the erase and the write enable command before
 * and its busy status polled after; without write enable nothing is written and nothing reports it.
 */
/* Level: PARAM[r] STATE[F,r] BUSY[r] */
SPL_Status SPIM_DmaWriteStart(uint32_t command, uint32_t address, uint32_t sramAddress,
                              uint32_t length);

/* Opens the memory mapped read window at SPIM_MAP_BASE; the cache starts empty.
 * PARAM: command is not SPIM_READ*.
 * STATE: as SPIM_Select; the select line is active.
 * BUSY: a transfer is in progress; nothing written.
 * Caller: the memory is ready. No other SPIM function except SPIM_MapExit while the window is open.
 * A memory that limits the select low time (PSRAM) needs the bus clock for one 16-byte line. */
/* Level: PARAM[r] STATE[F,r] BUSY[r] */
SPL_Status SPIM_MapEnter(uint32_t command);

/* Closes the window; single commands and DMA are possible again.
 * STATE: the module clock is off (FULL); the window is not open. It is open after a chip reset;
 * closing it needs no good SPIM_Init.
 * HW: the window is still open.
 * Caller: at least 250 bus clocks since the last access to the window (TRM 6.29.5), no interrupt
 * handler or PDMA channel that still uses it. */
/* Level: STATE[F,r] HW[r] */
SPL_Status SPIM_MapExit(void);

#ifdef __cplusplus
}
#endif

#endif /* M460_SPIM_H */
