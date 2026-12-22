#ifndef M460_SDH_H
#define M460_SDH_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* SDH driver: SD card host SDH0 and SDH1, command level (TRM M463/M467 Rev 1.03 section 6.31,
 * Docs/v0.1_SDH_CONTRACT.md).
 *
 * One transfer object is one SD command with its response and its data. The driver does not know
 * the state of the card: identification, card status bits, capacity, stop command and the file
 * system belong to the layer above; Examples/M460_HwTest/hw_sdh.c shows the sequence from power-on
 * to the first sector.
 *
 * Bring-up: kernel clock 100..400 kHz (CLK_KERNEL_SDHx), CLK_PERIPH_SDHx clock,
 * SYS_ResetPeripheral, pins, SDH_HostInit, SDH_SendClocks(74), then commands. The SD clock is the
 * kernel clock; HCLK must be faster. It may change between two commands, up to 25 MHz (default
 * speed) after identification.
 *
 * After SDH_HostInit, an error or SDH_AbortCommand the first call is SDH_SendClocks: the end of a
 * reset needs SD clocks, and the chip cuts a command that comes too early without a sign.
 * SDH_StartCommand answers STATE until then.
 *
 * A command: SDH_StartCommand, then SDH_StepCommand until it returns something else than SPL_BUSY.
 * The end of a command without data gives no interrupt, so it is polled (about 100 SD clocks); the
 * end of a data transfer gives SDH_INTERRUPT_DATA.
 *
 * Buffers: SRAM 0x20000000..0x2007FFFF, 512 Kbyte as on the M467HJ. Parts with less SRAM are not
 * checked.
 *
 * Not in v0.1: scatter-gather DMA, card detection by DAT3, wake-up, clock output between commands,
 * SDIO interrupt, SD card signalling at 1.8 V.
 *
 * Check level: instance, module clock and NULL checks are FULL only. Command, lengths, buffer and
 * the state of the host are checked at every level.
 *
 * Concurrency: one context per instance, or the interrupt masked around the call. */

/* SDH_CommandTypeDef.response */
#define SDH_RESPONSE_NONE 0U
#define SDH_RESPONSE_SHORT 1U     /* R1, R1b, R6, R7: number of the command, CRC checked */
#define SDH_RESPONSE_UNCHECKED 2U /* R3: 48 bits without both */
#define SDH_RESPONSE_LONG 3U      /* R2: 136 bits */

/* SDH_CommandTypeDef.data */
#define SDH_DATA_NONE 0U
#define SDH_DATA_READ 1U  /* card to memory */
#define SDH_DATA_WRITE 2U /* memory to card */

/* SDH_CommandTypeDef.errors, valid after SPL_ERR_HW */
#define SDH_ERROR_RESPONSE_TIMEOUT 0x01U /* no response, card absent */
#define SDH_ERROR_RESPONSE_CRC 0x02U
#define SDH_ERROR_RESPONSE_INDEX 0x04U /* answer to another command */
#define SDH_ERROR_DATA_TIMEOUT 0x08U   /* no data from the card */
#define SDH_ERROR_DATA_CRC 0x10U
#define SDH_ERROR_WRITE_REFUSED 0x20U /* the card reports a CRC or a programming error */
#define SDH_ERROR_DMA 0x40U           /* memory access refused */

/* SDH_ReadStatus */
#define SDH_STATUS_CARD_ABSENT 0x01U  /* level of the card detect pin: high */
#define SDH_STATUS_CARD_CHANGED 0x02U /* only with SDH_INTERRUPT_CARD enabled */
#define SDH_STATUS_DAT0_HIGH 0x04U    /* 0: the card is busy; follows the line only with clocks */
#define SDH_STATUS_RUNNING 0x08U      /* a command, clocks or a reset are not finished */

/* SDH_SetInterrupts */
#define SDH_INTERRUPT_DATA 0x0001U /* data transfer finished or broken off */
#define SDH_INTERRUPT_CRC 0x0002U  /* also set by every R3 response */
#define SDH_INTERRUPT_CARD 0x0100U /* card detect pin changed */
#define SDH_INTERRUPT_RESPONSE_TIMEOUT 0x1000U
#define SDH_INTERRUPT_DATA_TIMEOUT 0x2000U /* enable with RESPONSE_TIMEOUT: it can come first */
#define SDH_INTERRUPT_DMA 0x10000U         /* memory access refused */
#define SDH_INTERRUPT_ALL 0x13103U

#define SDH_BLOCK_COUNT_MAX 255U
#define SDH_BLOCK_SIZE_MAX 2048U

typedef struct
{
    uint32_t argument;
    uint32_t timeoutClocks; /* 1..0xFFFFFF SD clocks for the response, and for each data block read;
                             * the first block counts from the command on */
    uint32_t *buffer;       /* SRAM, word aligned; NULL without data */
    uint16_t blockSize;     /* 1..2048 bytes; blockSize * blockCount is a multiple of 4 */
    uint8_t blockCount;     /* 1..255 */
    uint8_t command;        /* 0..63 */
    uint8_t response;       /* SDH_RESPONSE_* */
    uint8_t data;           /* SDH_DATA_* */

    /* written by SDH_StepCommand */
    uint32_t answer[4]; /* [0]: the 32 bits after the command number; LONG: bits 127..0, [0] first,
                         * bits 7..0 (CRC) read 0 */
    uint32_t errors;    /* SDH_ERROR_* */
} SDH_CommandTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* Argument 0, short response, no data, time-out 0xFFFFFF, no error.
 * PARAM: command is NULL (FULL).
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status SDH_CommandStructInit(SDH_CommandTypeDef *command);

/* One data line, no interrupt, card detection by the pin, no old flag.
 * Write order: interrupts off; controller and DMA on; settings; flags cleared.
 * PARAM: unknown instance (FULL).
 * STATE: the module clock is off (FULL).
 * BUSY: a command, clocks or a reset are not finished: SDH_AbortCommand.
 * HW: a setting does not read back.
 * State on failure: BUSY writes nothing. HW: the controller is off; every call but SDH_HostInit,
 * SDH_HostDisable, SDH_ReadStatus, SDH_ClearCardEvent and SDH_SetInterrupts(sdh, 0) answers STATE,
 * as without SDH_HostInit.
 * Caller: pins and kernel clock; at least 1 ms between supply of the card and the first clocks. */
/* Level: HW[r] BUSY[r] */
SPL_Status SDH_HostInit(SDH_T *sdh);

/* Controller and DMA off, interrupts off, flags cleared. A result that SDH_StepCommand did not read
 * is lost, that call answers STATE from then on.
 * PARAM: unknown instance (FULL).
 * STATE: the module clock is off (FULL).
 * BUSY: a command, clocks or a reset are not finished.
 * Caller: the card stays in its state; a card in its busy time must not lose its supply. */
/* Level: BUSY[r] */
SPL_Status SDH_HostDisable(SDH_T *sdh);

/* Data lines of the host: 1 or 4.
 * PARAM: unknown instance (FULL); another number.
 * STATE: the module clock is off (FULL); no SDH_HostInit.
 * BUSY: a command, clocks or a reset are not finished.
 * Caller: the card is switched first (ACMD6), both must agree. */
/* Level: PARAM[r] STATE[r] BUSY[r] */
SPL_Status SDH_SetBusWidth(SDH_T *sdh, uint32_t lines);

/* Clocks without a command: 74 after power-on, 8 after an error or an abort and to let the card go
 * on (busy time on DAT0).
 * PARAM: unknown instance (FULL); another number.
 * STATE: the module clock is off (FULL); no SDH_HostInit.
 * BUSY: a command, clocks or a reset are not finished.
 * Caller: finished when SDH_STATUS_RUNNING is 0. */
/* Level: PARAM[r] STATE[r] BUSY[r] */
SPL_Status SDH_SendClocks(SDH_T *sdh, uint32_t clocks);

/* Sends the command and starts the response and the data that belong to it.
 * PARAM: unknown instance, command is NULL (FULL); command, response, data, timeoutClocks, block
 * size or count outside their range; buffer not word aligned or not inside SRAM; data without a
 * response.
 * STATE: the module clock is off (FULL); no SDH_HostInit; no SDH_SendClocks since SDH_HostInit, an
 * error or SDH_AbortCommand.
 * BUSY: the last command, clocks or a reset are not finished, or the result of the last command was
 * not read: SDH_StepCommand or SDH_AbortCommand first.
 * State on failure: nothing is sent.
 * Caller: card present and not busy (DAT0); SDH_DATA_WRITE changes the card; the buffer is left
 * alone until the end, also after SDH_AbortCommand until SDH_STATUS_RUNNING is 0. */
/* Level: PARAM[F,r] STATE[r] BUSY[r] */
SPL_Status SDH_StartCommand(SDH_T *sdh, const SDH_CommandTypeDef *command);

/* Looks for the end of the command of SDH_StartCommand; fills answer and errors at the end.
 * PARAM: unknown instance, command is NULL (FULL).
 * STATE: the module clock is off (FULL); no SDH_HostInit; no command runs: it has ended, or was
 * aborted.
 * BUSY: not finished.
 * HW: see errors; a data transfer can have moved part of the data. The host is reset by this call
 * and refuses with BUSY until that is done; then SDH_SendClocks before the next command.
 * Caller: the same object as in SDH_StartCommand, unchanged. A time
 * bound of its own: without SD clock the time-out of the chip does not run. Card errors in the
 * answer (R1) are for the caller. After an error in a data transfer the card may still be sending:
 * CMD12, then CMD13. */
/* Level: PARAM[F] STATE[r] HW[r] BUSY[r] */
SPL_Status SDH_StepCommand(SDH_T *sdh, SDH_CommandTypeDef *command);

/* Ends the command where it stands; the settings stay. SDH_StepCommand answers STATE from then on.
 * PARAM: unknown instance (FULL).
 * STATE: the module clock is off (FULL); no SDH_HostInit.
 * Caller: finished when SDH_STATUS_RUNNING is 0; then SDH_SendClocks, CMD12 and CMD13 as after an
 * error. A write that is cut can leave a damaged sector. */
/* Level: STATE[r] */
SPL_Status SDH_AbortCommand(SDH_T *sdh);

/* SDH_STATUS_*. The card detect level is valid after SDH_HostInit, which selects the pin as source.
 * PARAM: unknown instance, status is NULL (FULL).
 * STATE: the module clock is off (FULL).
 * Caller: a socket without a card detect contact reads absent. */
/* Level: PARAM[F] */
SPL_Status SDH_ReadStatus(SDH_T *sdh, uint32_t *status);

/* Clears SDH_STATUS_CARD_CHANGED.
 * PARAM: unknown instance (FULL).
 * STATE: the module clock is off (FULL).
 * Caller: SDH_HostInit before: whether the flag falls while the controller is off is not known.
 * Then read SDH_STATUS_CARD_ABSENT; the contact bounces. */
/* Level: - */
SPL_Status SDH_ClearCardEvent(SDH_T *sdh);

/* Enables the interrupts in the mask (SDH_INTERRUPT_*) and disables the others (SDHx_IRQn).
 * PARAM: unknown instance (FULL); a bit outside SDH_INTERRUPT_ALL.
 * STATE: the module clock is off (FULL); interrupts is not 0 and there was no SDH_HostInit.
 * HW: the setting does not read back.
 * Caller: enables SDHx_IRQn in the NVIC, calls SDH_ClearCardEvent before it enables
 * SDH_INTERRUPT_CARD. The handler calls SDH_StepCommand, which clears the flags at the end of the
 * command, and SDH_ClearCardEvent. When SDH_StepCommand answers STATE there (a flag that came after
 * the end or an abort), the flag stays until the next command and the interrupt would come again at
 * once: the handler then calls SDH_SetInterrupts(sdh, SDH_INTERRUPT_CARD), or 0 when the card
 * interrupt is not used. Whoever starts a command sets the full mask after SDH_StartCommand: that
 * call clears old flags, and a flag that comes between the two calls is not lost. */
/* Level: PARAM[r] STATE[r] HW[r] */
SPL_Status SDH_SetInterrupts(SDH_T *sdh, uint32_t interrupts);

#ifdef __cplusplus
}
#endif

#endif /* M460_SDH_H */
