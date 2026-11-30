#ifndef STM32H7_CRC_H
#define STM32H7_CRC_H
#include <stddef.h>
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

/* CRC calculation unit (RM0433 Rev 9 section 21, Docs/v0.4B_CRC_WDG_CONTRACT.md). One instance
 * (CRC, AHB4), so the APIs take no instance. No static state, no waits. The unit has one
 * accumulating data register: a single owner at a time (thread, ISR, DMA / MDMA all share it); the
 * driver sets no critical section (provisional decision D-3 of the contract).
 *
 * Caller duties: RCC_EnablePeriphClock(RCC_PERIPH_CRC) before every call (STATE otherwise at FULL;
 * at FAST a missing clock is silent: writes are dropped and CRC_GetResult reads a masked 0 that
 * looks like a valid signature, code review B-8 / OPEN-CRC-B8: check
 * RCC_GetPeriphClock(RCC_PERIPH_CRC) once at start-up in a FAST image; RCC_AHB4LPENR.CRCLPEN for
 * sleep); one owner of CRC_DR; take CRC_GetResult before a new CRC_Init / CRC_Start (both discard
 * the accumulation); after Standby (register contents lost) call CRC_Init again; no feeding from an
 * ISR that interrupts a thread calculation. CRC_FeedBytes is not a watchdog service point. D-cache
 * coherency of a buffer written by another bus master (CACHE_InvalidateDCacheByAddr) is the
 * caller's.
 *
 * The result is the raw register (REV_OUT included, no final XOR). CRC-32/ISO-HDLC: polysize 32,
 * polynomial 0x04C11DB7, init 0xFFFFFFFF, rev_in byte, rev_out 1, then XOR 0xFFFFFFFF in software
 * (check value 0xCBF43926 for "123456789", host device model only, silicon: HW-056 / HW-057).
 * CRC_IDR is never accessed (width contradiction in the RM, HW-055; provisional decision D-4).
 * Names Start (CRC_Start restarts with DR = INIT) and the missing Restart / Reset verb are a
 * provisional naming decision (D-8). Word feeding byte order is not documented by the RM; a
 * 32-bit store is shifted in from bit 31 (H753 bench, HW-056): for byte streams use
 * CRC_Feed8 / CRC_FeedBytes (address order, word stores inside). */

#ifdef __cplusplus
extern "C"
{
#endif

/* CRC_CR.POLYSIZE encodings (RM0433 21.4.3). */
#define CRC_POLYSIZE_32 0U
#define CRC_POLYSIZE_16 1U
#define CRC_POLYSIZE_8 2U
#define CRC_POLYSIZE_7 3U

/* CRC_CR.REV_IN encodings (RM0433 21.4.3). */
#define CRC_REV_IN_NONE 0U
#define CRC_REV_IN_BYTE 1U
#define CRC_REV_IN_HALFWORD 2U
#define CRC_REV_IN_WORD 3U

typedef struct
{
    uint32_t polysize;   /* CRC_POLYSIZE_32 / 16 / 8 / 7 */
    uint32_t polynomial; /* odd (even polynomials are not supported), within the polynomial size */
    uint32_t init;       /* initial value, within the polynomial size (raw, not an output value) */
    uint32_t rev_in;     /* CRC_REV_IN_* */
    uint32_t rev_out;    /* 0 / 1 */
} CRC_InitTypeDef;

/* CRC-1: writes POL, CR (POLYSIZE, REV_IN, REV_OUT; RESET = 0) and INIT (DR = INIT); CRC_IDR is
 * kept. A dummy DR read comes first (RM0433 21.3.3: read DR before changing the polynomial of a
 * running calculation); any running accumulation is discarded. PARAM: NULL cfg, enum / range,
 * even polynomial, polynomial or init above the polynomial size. STATE: CRC clock off. Contract:
 * Docs/v0.4B_CRC_WDG_CONTRACT.md. */
/* Level: PARAM[F] STATE[F] */
SPL_Status CRC_Init(const CRC_InitTypeDef *cfg);
/* CRC-2: restarts the calculation with the configuration written by CRC_Init (CR.RESET, DR = INIT;
 * REV / POLYSIZE bits kept). STATE: CRC clock off. Provisional name (D-8). */
/* Level: STATE[F] */
SPL_Status CRC_Start(void);
/* CRC-3..5: one CRC_DR store of the data width (8 / 16 / 32 bit); the width selects the
 * calculation width and REV_IN applies to it. STATE: CRC clock off. */
/* Level: STATE[F] */
SPL_Status CRC_Feed8(uint8_t data);
/* Level: STATE[F] */
SPL_Status CRC_Feed16(uint16_t data);
/* Level: STATE[F] */
SPL_Status CRC_Feed32(uint32_t data);
/* CRC-6: feeds length bytes in address order (the result equals length CRC_Feed8 calls). With
 * REV_IN none / byte and length >= 4 the driver reads CR once and stores 4 bytes per 32-bit DR
 * store (first byte in bits 31:24), the rest (length mod 4) byte by byte; with REV_IN half word /
 * word only byte stores (IMP-011, D-4). Not a watchdog service point; the time is proportional
 * to length, bound owned by the caller. length 0: OK, no access. PARAM: NULL data
 * (0x0 is valid ITCM memory on H743, so NULL is rejected, not read). STATE: CRC clock off.
 * Provisional (D-4). */
/* Level: PARAM[F] STATE[F] */
SPL_Status CRC_FeedBytes(const uint8_t *data, uint32_t length);
/* CRC-7: *result = CRC_DR masked to the polynomial size (raw, REV_OUT applied, no final XOR).
 * Written on OK only. Whether DR read waits for a running calculation is not documented (OPEN-12).
 * PARAM: NULL result. STATE: CRC clock off. */
/* Level: PARAM[F] STATE[F] */
SPL_Status CRC_GetResult(uint32_t *result);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_CRC_H */
