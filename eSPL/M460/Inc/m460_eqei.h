#ifndef M460_EQEI_H
#define M460_EQEI_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* Quadrature encoder driver, EQEI0..EQEI3 (TRM M463/M467 Rev 1.03 section 6.13,
 * Docs/v0.1_EQEI_CONTRACT.md).
 *
 * Bring-up: module clock, pins, EQEI_StructInit, EQEI_Init, EQEI_SetCount, EQEI_Enable.
 * The counter runs from 0 to `maximum` and wraps in both directions. The unit timer copies the
 * counter into the hold register at fixed intervals (PCLK): the difference of two hold values is
 * the speed, free of software jitter. The index input can latch the counter or set it.
 * Not in v0.1: phase counting and directional counting modes, unit timer events that reset the
 * counter, index that resets the unit timer.
 *
 * Check level: instance, NULL and module clock checks are FULL only; configuration values, flag
 * masks and the "only while disabled" rule are checked at every level.
 *
 * Concurrency: one context per instance for the writing functions. */

/* Edges that count: both edges of A and B, or both edges of A. */
#define EQEI_RESOLUTION_X4 0U
#define EQEI_RESOLUTION_X2 1U

/* Input filter: an input level counts after 4 equal samples, one sample per n PCLK clocks. */
#define EQEI_FILTER_DIV1 0U
#define EQEI_FILTER_DIV2 1U
#define EQEI_FILTER_DIV4 2U
#define EQEI_FILTER_DIV16 3U
#define EQEI_FILTER_DIV32 4U
#define EQEI_FILTER_DIV64 5U
#define EQEI_FILTER_OFF 8U

/* Inverted inputs. */
#define EQEI_INVERT_A EQEI_CTL_CHAINV_Msk
#define EQEI_INVERT_B EQEI_CTL_CHBINV_Msk
#define EQEI_INVERT_INDEX EQEI_CTL_IDXINV_Msk

/* What a rising index edge does, besides its flag. RELOAD sets the counter to 0 when counting up,
 * to `maximum` when counting down; LATCH copies it for EQEI_GetIndexLatch. */
#define EQEI_INDEX_OFF 0U
#define EQEI_INDEX_FLAG 1U
#define EQEI_INDEX_LATCH 2U
#define EQEI_INDEX_RELOAD 3U
#define EQEI_INDEX_LATCH_RELOAD 4U

/* Flags of EQEI_ReadFlags (EQEI_STATUS bits). */
#define EQEI_FLAG_INDEX EQEI_STATUS_IDXF_Msk        /* index edge */
#define EQEI_FLAG_COMPARE EQEI_STATUS_CMPF_Msk      /* counter reached the compare value */
#define EQEI_FLAG_WRAP EQEI_STATUS_OVUNF_Msk        /* counter wrapped, either direction */
#define EQEI_FLAG_DIRECTION EQEI_STATUS_DIRCHGF_Msk /* direction changed */
#define EQEI_FLAG_UP EQEI_STATUS_DIRF_Msk           /* counting up now; cannot be cleared */
#define EQEI_FLAG_PHASE EQEI_STATUS_PHEF_Msk        /* A and B changed together: steps were lost */
#define EQEI_FLAG_UNIT EQEI_STATUS_UTIEF_Msk        /* unit timer interval over, hold value new */
#define EQEI_EVENTS_ALL                                                                            \
    (EQEI_FLAG_INDEX | EQEI_FLAG_COMPARE | EQEI_FLAG_WRAP | EQEI_FLAG_DIRECTION |                  \
     EQEI_FLAG_PHASE | EQEI_FLAG_UNIT)

typedef struct
{
    uint32_t resolution; /* EQEI_RESOLUTION_* */
    uint32_t filter;     /* EQEI_FILTER_* */
    uint32_t invert;     /* EQEI_INVERT_* or 0 */
    uint32_t swap;       /* 1: A and B exchanged (counting direction reversed) */
    uint32_t maximum;    /* 1..0xFFFFFFFF: counts per cycle - 1 */
    uint32_t index;      /* EQEI_INDEX_* */
    uint32_t unitClocks; /* 0: unit timer off; else interval in PCLK clocks, from 2 on */
    uint32_t interrupts; /* events (EQEI_EVENTS_ALL bits) that raise the interrupt */
} EQEI_InitTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* Fills cfg: X4, filter with one sample per clock, nothing inverted or swapped, full 32-bit range,
 * index off, unit timer off, no interrupt.
 * PARAM: cfg is NULL.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status EQEI_StructInit(EQEI_InitTypeDef *cfg);

/* Writes the whole configuration. The counter starts at 0, compare is off, flags are cleared; the
 * module stays disabled.
 * PARAM: eqei is not EQEI0..EQEI3, cfg is NULL (FULL); a value is not allowed.
 * STATE: the module clock is off (FULL); the module is enabled.
 * HW: a register does not read back (the counter and the two values of the unit timer are not
 * compared).
 * State on failure: PARAM and STATE write nothing. HW: interrupts off; EQEI_Enable, EQEI_SetCount
 * and EQEI_SetCompare answer STATE until EQEI_Init succeeds (a maximum register that takes no value
 * cannot be marked).
 * Caller: the direction flag of the chip is not reset: the first step after Init can report
 * EQEI_FLAG_DIRECTION, and an input level that changed while the module was disabled counts one
 * step right after EQEI_Enable (HW-078): take the value read after EQEI_Enable as the reference, or
 * EQEI_Enable, EQEI_Disable, EQEI_SetCount, EQEI_Enable while the encoder stands still. The filter
 * must pass the fastest edge: 4 samples shorter than the time between edges. */
/* Level: PARAM[F,r] STATE[r] HW[r] */
SPL_Status EQEI_Init(EQEI_T *eqei, const EQEI_InitTypeDef *cfg);

/* Starts counting from the present counter value; the unit timer starts at 0.
 * PARAM: eqei is not EQEI0..EQEI3.
 * STATE: the module clock is off (FULL); no good EQEI_Init.
 * Caller: none */
/* Level: STATE[r] */
SPL_Status EQEI_Enable(EQEI_T *eqei);

/* Stops counting and the unit timer. The counter value is kept.
 * PARAM: eqei is not EQEI0..EQEI3.
 * STATE: the module clock is off.
 * Caller: steps of the encoder are lost until EQEI_Enable. */
/* Level: - */
SPL_Status EQEI_Disable(EQEI_T *eqei);

/* Sets the counter; the chip accepts it only while disabled.
 * PARAM: eqei is not EQEI0..EQEI3 (FULL); count is above the configured maximum.
 * STATE: the module clock is off (FULL); the module is enabled; no good EQEI_Init.
 * Caller: none */
/* Level: PARAM[r] STATE[r] */
SPL_Status EQEI_SetCount(EQEI_T *eqei, uint32_t count);

/* *count = the counter now.
 * PARAM: eqei is not EQEI0..EQEI3, count is NULL.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status EQEI_GetCount(EQEI_T *eqei, uint32_t *count);

/* *count = the counter at the last end of a unit timer interval.
 * PARAM: eqei is not EQEI0..EQEI3, count is NULL.
 * STATE: the module clock is off.
 * Caller: valid after EQEI_FLAG_UNIT; differences are modulo (maximum + 1). */
/* Level: PARAM[F] */
SPL_Status EQEI_GetHold(EQEI_T *eqei, uint32_t *count);

/* *count = the counter at the last index edge (EQEI_INDEX_LATCH, EQEI_INDEX_LATCH_RELOAD).
 * PARAM: eqei is not EQEI0..EQEI3, count is NULL.
 * STATE: the module clock is off.
 * Caller: valid after EQEI_FLAG_INDEX. */
/* Level: PARAM[F] */
SPL_Status EQEI_GetIndexLatch(EQEI_T *eqei, uint32_t *count);

/* Sets the compare value and switches the compare function on (EQEI_FLAG_COMPARE); allowed while
 * counting.
 * PARAM: eqei is not EQEI0..EQEI3 (FULL); count is above the configured maximum.
 * STATE: the module clock is off (FULL); no good EQEI_Init.
 * Caller: the event comes when the counter reaches the value, not when it already has it. */
/* Level: PARAM[r] STATE[r] */
SPL_Status EQEI_SetCompare(EQEI_T *eqei, uint32_t count);

/* *flags = EQEI_FLAG_* bits. No side effect.
 * PARAM: eqei is not EQEI0..EQEI3, flags is NULL.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status EQEI_ReadFlags(EQEI_T *eqei, uint32_t *flags);

/* Clears events; others are not touched.
 * PARAM: eqei is not EQEI0..EQEI3, flags is empty or has bits outside EQEI_EVENTS_ALL.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[r] */
SPL_Status EQEI_ClearFlags(EQEI_T *eqei, uint32_t flags);

#ifdef __cplusplus
}
#endif

#endif /* M460_EQEI_H */
