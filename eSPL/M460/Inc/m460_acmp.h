#ifndef M460_ACMP_H
#define M460_ACMP_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* Analog comparator driver, comparators 0..3 (TRM M463/M467 Rev 1.03 section 6.46,
 * Docs/v0.1_ACMP_CONTRACT.md).
 *
 * Output 1: positive input above negative input. Comparators 0 and 1 share the unit ACMP01 (module
 * clock, interrupt), 2 and 3 the unit ACMP23.
 * Bring-up: module clock, pins (analog function 1), ACMP_StructInit, ACMP_Init, ACMP_Enable, setup
 * time (data sheet: 1 us with ACMP_SPEED_MEDIUM and _HIGH, 20 us with the others), then
 * ACMP_EnableInterrupt.
 * Interrupts: the driver does not touch the NVIC; the caller enables ACMP01_IRQn or ACMP23_IRQn.
 * The flag is set with its interrupt off too: a poller clears it once after the setup time.
 * ACMP_NEGATIVE_BANDGAP: the chip switches the band gap on when the input selects it (TRM
 * SYS_VREFCTL.VBGFEN = 0). Its start-up time is not in the TRM: the first results are not valid
 * until it has passed, or force it on before (SYS->VREFCTL.VBGFEN, register lock open).
 * The output also reaches the brake of EPWM (EPWM_BRAKE_ACMP0_.., ACMP1), the inputs of ECAP and
 * PDMA without further settings.
 * Not in v0.1: window compare, window latch, wake-up, new calibration (the chip loads its stored
 * trim at every enable), speed up clamp, filter of 128 and 256 clocks (OPEN-ACMP-1).
 *
 * Check level: NULL and module clock checks are FULL only; comparator number, values and the "only
 * while off" rule are checked at every level.
 *
 * Concurrency: one context per unit for the writing functions (shared reference register). */

#define ACMP_COUNT 4U
#define ACMP_REFERENCE_MAX 63U

/* Negative input. */
#define ACMP_NEGATIVE_PIN 0U       /* ACMPn_N */
#define ACMP_NEGATIVE_REFERENCE 1U /* own divider: source * reference / 63 */
#define ACMP_NEGATIVE_BANDGAP 2U
#define ACMP_NEGATIVE_DAC 3U /* DAC0 for comparators 0 and 1, DAC1 for 2 and 3 */
/* The comparator sees the PIN of the DAC (board: HW-048): it must be analog or an undriven input.
 */

/* Source of the divider. */
#define ACMP_REFERENCE_FROM_AVDD 0U
#define ACMP_REFERENCE_FROM_VREF 1U

/* Speed, propagation delay in the data sheet: 1.5 us, 0.8 us, 100 ns, 30 ns (typical). */
#define ACMP_SPEED_LOWEST 0U
#define ACMP_SPEED_LOW 1U
#define ACMP_SPEED_MEDIUM 2U
#define ACMP_SPEED_HIGH 3U

/* Edge of the output that sets the flag. */
#define ACMP_EDGE_BOTH 0U
#define ACMP_EDGE_RISING 1U
#define ACMP_EDGE_FALLING 2U

typedef struct
{
    uint32_t positive;        /* 0..3: pin ACMPn_P0..P3 */
    uint32_t negative;        /* ACMP_NEGATIVE_* */
    uint32_t referenceSource; /* ACMP_REFERENCE_FROM_*; used with ACMP_NEGATIVE_REFERENCE */
    uint32_t reference;       /* 0..63; used with ACMP_NEGATIVE_REFERENCE */
    uint32_t hysteresis;      /* 0, 20 or 40 mV */
    uint32_t speed;           /* ACMP_SPEED_* */
    uint32_t filterClocks; /* 0: off; 1, 2, 4, .. 64 bus clocks; for the edge flag, pin and ECAP */
    uint32_t inverted;     /* 1: output inverted */
    uint32_t edge;         /* ACMP_EDGE_* */
} ACMP_InitTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* Fills cfg: pin P0 against the own divider at 32 / 63 of AVDD, 20 mV hysteresis, medium speed, no
 * filter, not inverted, both edges.
 * PARAM: cfg is NULL.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status ACMP_StructInit(ACMP_InitTypeDef *cfg);

/* Configures a comparator that is off; it stays off, its interrupt is off, its flag clear.
 * PARAM: comparator above 3, a value is not allowed; cfg is NULL (FULL).
 * STATE: the module clock is off (FULL); the comparator is on.
 * HW: a register does not read back.
 * State on failure: PARAM and STATE write nothing. HW: comparator and divider are off; ACMP_Enable,
 * ACMP_SetReference and ACMP_EnableInterrupt answer STATE until ACMP_Init succeeds. A control or
 * divider register that takes no value at all cannot be marked: do not go on after HW.
 * Caller: inputs between 0 and AVDD. */
/* Level: PARAM[F,r] STATE[F,r] HW[r] */
SPL_Status ACMP_Init(uint32_t comparator, const ACMP_InitTypeDef *cfg);

/* Switches the comparator on.
 * PARAM: comparator above 3.
 * STATE: the module clock is off (FULL); the last ACMP_Init answered HW, or the application itself
 * has set the window latch (WLATEN), which marks that.
 * Caller: ACMP_Init was called: a comparator that was never set up starts with the reset
 * setting (it cannot be told from a valid one). The output is valid after the setup time and the
 * filter; the start can set the flag. */
/* Level: PARAM[r] STATE[F,r] */
SPL_Status ACMP_Enable(uint32_t comparator);

/* Switches the comparator and its interrupt off; the output goes to 0, inverted or not.
 * PARAM: comparator above 3.
 * STATE: the module clock is off (FULL).
 * Caller: an EPWM brake that follows this output is released. */
/* Level: PARAM[r] STATE[F] */
SPL_Status ACMP_Disable(uint32_t comparator);

/* New value of the divider (0..63), also while the comparator is on.
 * PARAM: comparator above 3, reference above 63.
 * STATE: the module clock is off (FULL); the comparator does not use its divider.
 * Caller: 0.6 us settling time; intermediate values can set the flag. */
/* Level: PARAM[r] STATE[F,r] */
SPL_Status ACMP_SetReference(uint32_t comparator, uint32_t reference);

/* Clears the flag and lets new edges raise the interrupt.
 * PARAM: comparator above 3.
 * STATE: the module clock is off (FULL); the comparator is off.
 * Caller: after the setup time. Handlers ACMP01_IRQHandler, ACMP23_IRQHandler. */
/* Level: PARAM[r] STATE[F,r] */
SPL_Status ACMP_EnableInterrupt(uint32_t comparator);

/* The flag no longer raises the interrupt.
 * PARAM: comparator above 3.
 * STATE: the module clock is off (FULL).
 * Caller: none */
/* Level: PARAM[r] STATE[F] */
SPL_Status ACMP_DisableInterrupt(uint32_t comparator);

/* *output = 0 or 1 after inversion, before the filter; *edge = 1 when the selected edge came
 * since the last ACMP_ClearFlag. No side effect.
 * PARAM: comparator above 3; output or edge is NULL (FULL).
 * STATE: the module clock is off (FULL).
 * Caller: a comparator that is off reads 0; its old flag, or one whose interrupt is off, is still
 * reported: a handler shared by two comparators asks only for those it enabled. */
/* Level: PARAM[F,r] STATE[F] */
SPL_Status ACMP_Read(uint32_t comparator, uint32_t *output, uint32_t *edge);

/* Clears the edge flag of one comparator.
 * PARAM: comparator above 3.
 * STATE: the module clock is off (FULL).
 * Caller: clear first, then read the output: a later edge sets the flag again. */
/* Level: PARAM[r] STATE[F] */
SPL_Status ACMP_ClearFlag(uint32_t comparator);

#ifdef __cplusplus
}
#endif

#endif /* M460_ACMP_H */
