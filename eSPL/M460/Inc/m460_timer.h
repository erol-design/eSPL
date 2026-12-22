#ifndef M460_TIMER_H
#define M460_TIMER_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* TIMER driver: 24-bit up counter TIMER0..TIMER3 (TRM M463/M467 Rev 1.03 section 6.10,
 * Docs/v0.1_TIMER_CONTRACT.md).
 *
 * The counter runs from the kernel clock selected with CLK_KernelClockConfig(CLK_KERNEL_TMRn, ..)
 * divided by the prescaler; the time-out flag is set when it reaches the compare value:
 *   period = prescaler * compare / kernel clock
 * Offered: one-shot, periodic and continuous counting, the time-out interrupt, the time-out as
 * trigger of EADC, DAC and PDMA. Not in v0.1: capture, event counting, toggle output, inter-timer
 * trigger, wake-up, the PWM function.
 *
 * Caller duties: the kernel clock is selected and CLK_PERIPH_TMRn is on before TIMER_Init; NVIC
 * belongs to the application.
 *
 * Check level: NULL, instance and clock-off checks are FULL only. Prescaler, compare value, mode,
 * trigger mask, flag mask and "counter is running" are checked at every level.
 *
 * Concurrency: no static state. One context per timer instance; different instances are
 * independent. */

/* Counting mode (TIMER_CTL.OPMODE encoding; 2 = toggle output is not offered). */
#define TIMER_MODE_ONE_SHOT 0U /* stops and clears the counter at the compare value */
#define TIMER_MODE_REPEAT 1U   /* restarts from 0 at the compare value */
#define TIMER_MODE_FREE_RUN 3U /* counts over the full 24 bits, flag at the compare value */

/* Units started by each time-out (TIMER_TRGCTL bits). */
#define TIMER_TRIGGER_EADC TIMER_TRGCTL_TRGEADC_Msk
#define TIMER_TRIGGER_PDMA TIMER_TRGCTL_TRGPDMA_Msk
#define TIMER_TRIGGER_DAC TIMER_TRGCTL_TRGDAC_Msk

#define TIMER_PRESCALER_MAX 256U
#define TIMER_COMPARE_MIN 2U
#define TIMER_COMPARE_MAX 0x00FFFFFFU

/* Flags of TIMER_ReadFlags / TIMER_ClearFlags (TIMER_INTSTS bits). */
#define TIMER_FLAG_TIMEOUT TIMER_INTSTS_TIF_Msk
#define TIMER_FLAG_WAKEUP TIMER_INTSTS_TWKF_Msk
#define TIMER_FLAGS_ALL (TIMER_FLAG_TIMEOUT | TIMER_FLAG_WAKEUP)

typedef struct
{
    uint32_t prescaler; /* 1..256 */
    uint32_t compare;   /* 2..0xFFFFFF counts */
    uint32_t mode;      /* TIMER_MODE_* */
    uint32_t triggers;  /* TIMER_TRIGGER_* mask, 0 = none */
} TIMER_InitTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* Writes the defaults: prescaler 1, compare TIMER_COMPARE_MAX, repeat mode, no trigger.
 * PARAM: cfg is NULL.
 * Caller: replace compare (TIMER_CalcPeriod) before TIMER_Init. */
/* Level: PARAM[F] */
SPL_Status TIMER_StructInit(TIMER_InitTypeDef *cfg);

/* Calculates cfg->prescaler and cfg->compare for a period in microseconds: smallest prescaler
 * that fits, compare value rounded to the nearest count (when the rounding passes 24 bits, the
 * next prescaler). The other members are not changed.
 * *errorPpm (may be NULL) = deviation of the resulting period in parts per million.
 * PARAM: cfg is NULL; clockHz or periodUs is 0; the real period (before any rounding) is shorter
 * than 2 counts or longer than 256 * 0xFFFFFF counts.
 * State on failure: cfg and *errorPpm not changed.
 * Caller: clockHz is the real kernel clock of the timer. */
/* Level: PARAM[F,r] */
SPL_Status TIMER_CalcPeriod(uint32_t clockHz, uint32_t periodUs, TIMER_InitTypeDef *cfg,
                            uint32_t *errorPpm);

/* Configures a stopped timer: timer function, no capture, no event input, triggers, mode,
 * prescaler, compare value, counter 0, interrupt off, flags cleared. The counter does not start.
 * PARAM: timer is not TIMER0..TIMER3; cfg is NULL; prescaler, compare, mode or triggers out of
 * range.
 * STATE: the module clock is off; the counter is enabled (every level: the mode of a running
 * counter is never changed).
 * BUSY: the counter was stopped but has not become inactive yet (2 kernel clocks).
 * HW: CTL or CMP does not read back as written (the trigger register is not compared).
 * State on failure: PARAM / STATE / BUSY: nothing written. HW: counter and interrupt off;
 * TIMER_StartCounter, TIMER_SetCompare, TIMER_ClearCounter and TIMER_InterruptConfig(1) answer
 * STATE until TIMER_Init succeeds (not when CTL itself does not take the write).
 * Recovery: BUSY: call again with your own bound; it stays BUSY when the kernel clock is missing.
 * Caller: kernel clock selected and running. */
/* Level: PARAM[F,r] STATE[F,r] HW[r] BUSY[r] */
SPL_Status TIMER_Init(TIMER_T *timer, const TIMER_InitTypeDef *cfg);

/* Stops the counter, interrupt and triggers off, flags cleared. The timer needs TIMER_Init again:
 * start, compare value, clear and interrupt enable answer STATE until then.
 * PARAM: timer is not TIMER0..TIMER3.
 * STATE: the module clock is off.
 * BUSY: everything written, the counter is still active for up to 2 kernel clocks: call again
 * before the kernel clock is switched off or changed.
 * Caller: none */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status TIMER_DeInit(TIMER_T *timer);

/* Starts counting from the present count (0 after TIMER_Init or TIMER_ClearCounter).
 * PARAM: timer is not TIMER0..TIMER3.
 * STATE: the module clock is off; TIMER_Init missing, failed or undone by TIMER_DeInit; the counter
 * is enabled already; the time-out flag is still set (it would report a time-out that did not
 * happen yet). The last three are checked at every level.
 * BUSY: a stop or a counter clear is still in progress.
 * HW: the enable bit does not read back 1, and no time-out came either.
 * State on failure: nothing written (HW: enable bit written).
 * Caller: the first period is up to 2 kernel clocks plus one prescaler period longer. */
/* Level: PARAM[F] STATE[F,r] HW[r] BUSY[r] */
SPL_Status TIMER_StartCounter(TIMER_T *timer);

/* Stops counting; the count is kept. Not running: SPL_OK.
 * PARAM: timer is not TIMER0..TIMER3.
 * STATE: the module clock is off.
 * HW: the enable bit still reads 1.
 * Caller: the counter may count for up to 2 more kernel clocks (TIMER_IsRunning). */
/* Level: PARAM[F] STATE[F] HW[r] */
SPL_Status TIMER_StopCounter(TIMER_T *timer);

/* *running = 1 while the counter is enabled or still active, else 0.
 * PARAM: timer is not TIMER0..TIMER3; running is NULL.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[F] STATE[F] */
SPL_Status TIMER_IsRunning(TIMER_T *timer, uint8_t *running);

/* Writes a new compare value. One-shot and repeat mode: the count restarts from 0. Free run: the
 * count goes on.
 * PARAM: timer is not TIMER0..TIMER3; compare out of range (every level: 0 and 1 put the timer
 * into an undefined state).
 * STATE: the module clock is off; not configured (every level).
 * HW: the value does not read back.
 * Caller: in free run mode keep the new value ahead of the count, else the flag comes one full
 * 24-bit round later. */
/* Level: PARAM[F,r] STATE[F,r] HW[r] */
SPL_Status TIMER_SetCompare(TIMER_T *timer, uint32_t compare);

/* *count = present count (0..0xFFFFFF).
 * PARAM: timer is not TIMER0..TIMER3; count is NULL.
 * STATE: the module clock is off.
 * BUSY: a counter clear is in progress; *count not changed.
 * Caller: none */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status TIMER_ReadCounter(TIMER_T *timer, uint32_t *count);

/* Sets count and prescaler back to 0. The clear takes some kernel clocks; until then
 * TIMER_ReadCounter and TIMER_StartCounter return SPL_BUSY.
 * PARAM: timer is not TIMER0..TIMER3.
 * STATE: the module clock is off; not configured (every level).
 * Caller: none */
/* Level: PARAM[F] STATE[F,r] */
SPL_Status TIMER_ClearCounter(TIMER_T *timer);

/* *flags = TIMER_FLAG_* bits of TIMER_INTSTS. No side effect.
 * PARAM: timer is not TIMER0..TIMER3; flags is NULL.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[F] STATE[F] */
SPL_Status TIMER_ReadFlags(TIMER_T *timer, uint32_t *flags);

/* Clears the given flags (write-1-to-clear, direct write of the mask, then a read-back as ordering
 * barrier).
 * PARAM: timer is not TIMER0..TIMER3; flags is 0 or has a bit outside TIMER_FLAGS_ALL.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[F,r] STATE[F] */
SPL_Status TIMER_ClearFlags(TIMER_T *timer, uint32_t flags);

/* Time-out interrupt of the timer on (1) or off (0).
 * PARAM: timer is not TIMER0..TIMER3; enable above 1.
 * STATE: the module clock is off; the counter runs in one-shot mode (every level: the hardware
 * clears the enable bit of the same register at the time-out, a read-modify-write at that moment
 * would start the counter again); enable is 1 and the timer is not configured (every
 * level).
 * HW: the bit does not read back as written.
 * State on failure: nothing written (HW: bit written).
 * Caller: a time-out flag that is already set raises the interrupt at once; do not call it while
 * the handler of the same timer can write the timer. */
/* Level: PARAM[F,r] STATE[F,r] HW[r] */
SPL_Status TIMER_InterruptConfig(TIMER_T *timer, uint32_t enable);

#ifdef __cplusplus
}
#endif

#endif /* M460_TIMER_H */
