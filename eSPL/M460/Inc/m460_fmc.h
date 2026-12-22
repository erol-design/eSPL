#ifndef M460_FMC_H
#define M460_FMC_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* FMC driver: erase and program APROM pages, read the unique id (TRM M463/M467 Rev 1.03 section
 * 6.5, Docs/v0.1_FMC_CONTRACT.md).
 *
 * Every operation is started by one call and finished by polling FMC_GetResult:
 *   FMC_EnableUpdate -> FMC_StartPageErase -> poll -> FMC_StartProgram64 -> poll -> ...
 *   -> FMC_DisableUpdate
 * Not in v0.1, on purpose: LDROM, user configuration (CONFIG), security lock, OTP, XOM, bank erase
 * and bank remap. Reading flash data needs no driver: APROM is memory-mapped.
 *
 * Caller duties: register lock open from FMC_EnableUpdate to FMC_DisableUpdate; stable supply
 * (the controller refuses the operation when a brown-out is detected, the result is SPL_ERR_HW);
 * never erase the pages the program runs from. While an operation runs in the flash bank the CPU
 * fetches code from, the CPU stands still until it ends (a page erase takes milliseconds):
 * interrupts and watchdog feeding wait too. Run from SRAM or from the other bank when that matters.
 *
 * Every FMC_Start* answers before the operation exists: anything but SPL_OK means nothing was
 * started, and FMC_GetResult then reports the previous operation. Check the answer of the Start*
 * call before polling.
 * Cache: the CPU reads flash through a cache (TRM 6.4, 4 KB). The board test FMC-9 reads a page,
 * erases it and reads 0xFFFFFFFF at once, so the ISP commands keep the cache coherent on this chip
 * (measured, the TRM does not say it); FMC_FTCTL.CACHEINV is not used.
 *
 * Check level: NULL and clock checks are FULL only. Address range and alignment, "register lock
 * closed", "update not enabled", "operation running", "error not cleared" and "target not erased"
 * are checked at every level.
 *
 * Concurrency: one controller, one set of registers: one context only, never from an interrupt
 * while another context can have an operation running. */

#define FMC_PAGE_BYTES 0x1000U /* erase unit */
/* APROM size of the part, a build option: 0x00100000 (1 MB, default: default part M467KJHAN,
 * bench part M467HJHAN and the other 1 MB parts), 0x00080000 (512 KB) or 0x00040000 (256 KB,
 * M463KGCAE); TRM sections 3.3.1-2. */
#ifndef M460_APROM_BYTES
#define M460_APROM_BYTES 0x00100000U
#endif
#define FMC_APROM_LIMIT M460_APROM_BYTES /* first address after APROM */
#define FMC_UID_WORDS 3U

/* Error flags of FMC_ReadErrors (FMC_ISPSTS bits). */
#define FMC_ERROR_ISP FMC_ISPSTS_ISPFF_Msk /* command refused: region, protection, brown-out */
#define FMC_ERROR_CONFLICT FMC_ISPSTS_ISPCERR_Msk /* registers accessed during an operation */
#define FMC_ERROR_VERIFY FMC_ISPSTS_PGFF_Msk      /* programmed data reads back different */
#define FMC_ERRORS_ALL (FMC_ERROR_ISP | FMC_ERROR_CONFLICT | FMC_ERROR_VERIFY)

#ifdef __cplusplus
extern "C"
{
#endif

/* Enables ISP and the APROM update (not LDROM, not CONFIG). A pending fail flag is kept.
 * STATE: the register lock is closed; the ISP clock is off.
 * HW: the enable bits do not read back (at FAST also the closed lock).
 * Caller: register lock open; call FMC_DisableUpdate when the update is finished or given up. */
/* Level: STATE[F] HW[r] */
SPL_Status FMC_EnableUpdate(void);

/* Disables the APROM update and ISP. A pending fail flag is kept.
 * STATE: the register lock is closed; the ISP clock is off.
 * BUSY: an operation is running; nothing written.
 * HW: the enable bits still read 1 (at FAST also the closed lock).
 * Caller: register lock open. */
/* Level: STATE[F] HW[r] BUSY[r] */
SPL_Status FMC_DisableUpdate(void);

/* Starts the erase of the 4 KB page at `address`.
 * PARAM: address is not a page start, or not below FMC_APROM_LIMIT.
 * STATE: the ISP clock is off (FULL); register lock closed, update not enabled, or an error of an
 * earlier operation is still set except FMC_ERROR_VERIFY, which an erase clears (every level).
 * BUSY: an operation is running.
 * State on failure: nothing written.
 * Caller: no code, constant or vector of the running program in that page; result by
 * FMC_GetResult. */
/* Level: PARAM[r] STATE[F,r] BUSY[r] */
SPL_Status FMC_StartPageErase(uint32_t address);

/* Starts programming one word.
 * PARAM: address is not a multiple of 4, or not below FMC_APROM_LIMIT.
 * STATE: the ISP clock is off (FULL); register lock closed, update not enabled, an error of an
 * earlier operation is still set, or the target word is not erased (every level: programming it
 * would leave the AND of old and new data).
 * BUSY: an operation is running.
 * State on failure: nothing written.
 * Caller: result by FMC_GetResult. */
/* Level: PARAM[r] STATE[F,r] BUSY[r] */
SPL_Status FMC_StartProgram(uint32_t address, uint32_t data);

/* Starts programming two words (faster per byte than FMC_StartProgram).
 * PARAM: address is not a multiple of 8, or not below FMC_APROM_LIMIT.
 * STATE: as FMC_StartProgram, for both words.
 * BUSY: an operation is running.
 * State on failure: nothing written.
 * Caller: result by FMC_GetResult. */
/* Level: PARAM[r] STATE[F,r] BUSY[r] */
SPL_Status FMC_StartProgram64(uint32_t address, uint32_t dataLow, uint32_t dataHigh);

/* Starts reading one word of the 96-bit unique id of the chip; the word comes from FMC_GetData.
 * PARAM: index above 2.
 * STATE: the ISP clock is off (FULL); register lock closed, ISP not enabled, or an error of an
 * earlier operation is still set (every level).
 * BUSY: an operation is running.
 * State on failure: nothing written.
 * Caller: none */
/* Level: PARAM[r] STATE[F,r] BUSY[r] */
SPL_Status FMC_StartUidRead(uint32_t index);

/* Result of the last operation. No side effect.
 * STATE: the ISP clock is off.
 * BUSY: still running.
 * HW: an error flag is set (FMC_ReadErrors); the page or word must be taken as undefined.
 * Caller: bound the polling with your own time base (datasheet: page erase below 160 ms). */
/* Level: STATE[F] HW[r] BUSY[r] */
SPL_Status FMC_GetResult(void);

/* *data = word read by FMC_StartUidRead.
 * PARAM: data is NULL.
 * STATE: the ISP clock is off.
 * BUSY: still running.
 * HW: an error flag is set; *data not changed.
 * Caller: only after FMC_StartUidRead, else the content is the last data written. */
/* Level: PARAM[F] STATE[F] HW[r] BUSY[r] */
SPL_Status FMC_GetData(uint32_t *data);

/* *errors = FMC_ERROR_* bits. No side effect.
 * PARAM: errors is NULL.
 * STATE: the ISP clock is off.
 * Caller: none */
/* Level: PARAM[F] STATE[F] */
SPL_Status FMC_ReadErrors(uint32_t *errors);

/* Clears the error flags. FMC_ERROR_VERIFY can only be cleared by a command: in that case a
 * company id read is started and FMC_GetResult tells when it is done.
 * STATE: the ISP clock is off (FULL); register lock closed, or ISP not enabled (every level).
 * BUSY: an operation is running; nothing written.
 * HW: FMC_ERROR_ISP or FMC_ERROR_CONFLICT still reads 1 after the clear; no command started.
 * State on failure: STATE / BUSY: nothing written. HW: the clear was written.
 * Caller: deal with the error first: after the clear the failed write leaves no trace. */
/* Level: STATE[F,r] HW[r] BUSY[r] */
SPL_Status FMC_ClearErrors(void);

#ifdef __cplusplus
}
#endif

#endif /* M460_FMC_H */
