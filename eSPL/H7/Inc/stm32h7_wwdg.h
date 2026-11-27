#ifndef STM32H7_WWDG_H
#define STM32H7_WWDG_H
#include <stddef.h>
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

/* Window watchdog WWDG1 (RM0433 Rev 9 section 44, Docs/v0.4B_CRC_WDG_CONTRACT.md). One instance
 * (APB3, clock RCC_PERIPH_WWDG1), so the APIs take no instance. No static state, no waits.
 *
 * Start order (strict reading of RM0433 8.7.44 / 8.5.8 and ES0392 2.2.1): RCC_SetWwdgResetScope
 * (RCC_GCR.WW1RSC = 1) -> RCC_EnablePeriphClock(RCC_PERIPH_WWDG1) (WWDG1EN is rs: set only, cleared
 * by a system reset only) -> WWDG_Init -> [WWDG_EnableEarlyWakeup] -> WWDG_Start ->
 * [WWDG_ClearEarlyWakeupFlag -> NVIC]. WWDG_Init neither starts the watchdog nor enables EWI.
 *
 * Irreversible APIs: WWDG_Start (WDGA, until a system reset) and WWDG_EnableEarlyWakeup (EWI, until
 * reset). WWDG_Start needs WWDG_START_CONFIRM at every check level. Every value written to CR / CFR
 * is masked with its field mask at EVERY level (counter & 0x7F, window & 0x7F, timebase & 7), so a
 * caller value can never set WDGA, EWI or a reserved bit by accident: WWDG_Refresh cannot start the
 * watchdog (it writes (CR & WDGA) | (counter & 0x7F)); the WDGA write exists only in WWDG_Start.
 *
 * Caller duties: feed from thread context only, never from an ISR or the EWI handler (CCL-2
 * WDG-02a; library policy, not an RM rule); feed only on progress evidence; the window is the
 * caller's: the driver does not check the counter against the window, so an early feed resets the
 * device (provisional decision D-1); read the counter with WWDG_GetCounter, feed when T <= W; the
 * longest operation without a feed must be shorter than the timeout (WDG-11; the first timeout can
 * be one prescaler period short, RM0433 44.3.4); VDD >= 2.7 V (ES0392 2.2.23, no workaround: with
 * VOS0 / VOS1 and VDD < 2.7 V the WWDG may not reset and its reset flag may not be set); clear a
 * stale EWIF after WWDG_Start and before the NVIC enable (HW-058);
 * DBGMCU_SetFreeze(DBGMCU_FREEZE_WWDG1, 1) in development builds. The WWDG does not run in Stop /
 * Standby (APB3 clock stops, derived). ES0392 2.2.1 (AXI domain lock with a watchdog reset limited
 * to the CPU): WWDG_Init and WWDG_Start refuse to run with RCC_GCR.WW1RSC = 0 (K / V).
 * ES0392 2.2.23: caller / documentation.
 *
 * Code review note B-3 (2026-11-18, documentation only; OPEN-WDG-B3): the counter runs at
 * PCLK3 / (4096 * 2^WDGTB). Changing PCLK3 or SYSCLK after WWDG_Start (RCC_SetSysclkSource,
 * RCC_SetD1Prescalers, HPRE / PPRE3) moves the timeout AND the window in wall-clock time and can
 * turn a correct feed into an early feed (reset). The RCC module does not refuse such a call while
 * WDGA = 1: finish the clock configuration before WWDG_Start. WWDG_CalcTimeoutUs uses the PCLK3
 * of the call.
 *
 * Provisional user decisions (contract D-1..D-8, not yet decided): D-1 no window check in
 * WWDG_Refresh; D-2 option B (range checks are validations, FULL only: at FAST a counter below 0x40
 * starts with T6 = 0 and the result is an immediate system reset); D-6 WWDG_Init is allowed while
 * WDGA = 1; D-8 the names Init / Refresh. */

#ifdef __cplusplus
extern "C"
{
#endif

/* Confirmation key of WWDG_Start ('WWDG'). */
#define WWDG_START_CONFIRM 0x57574447UL

#define WWDG_TIMEBASE_MAX 7U
#define WWDG_COUNTER_MIN 0x40U /* T6 must be 1: T6 = 0 resets at once (RM0433 44.3.5) */
#define WWDG_COUNTER_MAX 0x7FU
#define WWDG_WINDOW_MIN 0x40U
#define WWDG_WINDOW_MAX 0x7FU

/* WWDG-1: CFR = (CFR & EWI) | WDGTB | W (EWI is kept, never set here; masks at every level). SR /
 * EWIF is not cleared. Not checked (caller): window against counter. PARAM: timebase > 7, window
 * outside 0x40..0x7F. STATE: WWDG clock off; RCC_GCR.WW1RSC = 0. Allowed while WDGA = 1 (D-6
 * provisional; the effect on the running counter is HW-052). */
/* Level: PARAM[F] STATE[F] */
SPL_Status WWDG_Init(uint32_t timebase, uint32_t window);
/* WWDG-2: sets CFR.EWI (Irreversible, until reset), then reads CFR back. STATE: WWDG clock off.
 * HW (every level): EWI reads 0 after the write; State on failure: CFR was written, EWI not set,
 * nothing to undo; recovery: fix the clock, call again (idempotent). A pending EWIF raises an
 * interrupt once EWI is set: clear it after WWDG_Start. */
/* Level: STATE[F] HW[r] */
SPL_Status WWDG_EnableEarlyWakeup(void);
/* WWDG-3: CR = WDGA | (counter & 0x7F), then CR is read back. Irreversible (until a system reset).
 * PARAM: wrong confirm key (every level, nothing written); counter outside 0x40..0x7F (V).
 * STATE: WDGA already 1 (use WWDG_Refresh; every level); RCC_GCR.WW1RSC = 0 (every level);
 * WWDG clock off (V). HW (every level): WDGA reads 0 after the write; State on failure: CR was
 * written, the watchdog is NOT running, the counter may have changed; recovery: fix the clock /
 * reset scope, call again. At FAST a clock-off start returns HW, at FULL STATE. */
/* Level: PARAM[F,r] STATE[F,r] HW[r] */
SPL_Status WWDG_Start(uint32_t counter, uint32_t confirm);
/* WWDG-4: CR = (CR & WDGA) | (counter & 0x7F): reloads the counter, never sets WDGA. An early feed
 * (counter above the window) resets the device: no window check (D-1 provisional). PARAM: counter
 * outside 0x40..0x7F. STATE: WWDG clock off; watchdog not started (WDGA = 0). */
/* Level: PARAM[F] STATE[F] */
SPL_Status WWDG_Refresh(uint32_t counter);
/* WWDG-5: *counter = CR & 0x7F (valid with WDGA = 0 too: the counter free-runs). PARAM: NULL.
 * STATE: WWDG clock off. */
/* Level: PARAM[F] STATE[F] */
SPL_Status WWDG_GetCounter(uint32_t *counter);
/* WWDG-6: *started = WDGA. PARAM: NULL. STATE: WWDG clock off. */
/* Level: PARAM[F] STATE[F] */
SPL_Status WWDG_IsStarted(uint8_t *started);
/* WWDG-7: *flag = SR.EWIF (1 also while the interrupt is not enabled; WDGA = 0 behaviour: HW-058).
 * PARAM: NULL. STATE: WWDG clock off. */
/* Level: PARAM[F] STATE[F] */
SPL_Status WWDG_GetEarlyWakeupFlag(uint8_t *flag);
/* WWDG-8: SR = 0 (EWIF is rc_w0), then SR is read back (METHOD 1.7: ISR-safe, the clear has reached
 * the peripheral when the call returns). STATE: WWDG clock off. */
/* Level: STATE[F] */
SPL_Status WWDG_ClearEarlyWakeupFlag(void);
/* WWDG-9: *timeout_us = 4096 * 2^timebase * ((counter & 0x3F) + 1) * 1e6 / pclk_hz (pclk_hz =
 * RCC_GetClocks().pclk3_hz). Pure calculation. The first timeout can be one prescaler period short:
 * budget with the shortest value. PARAM: pclk_hz 0, timebase > 7, counter outside 0x40..0x7F, NULL
 * output, result above UINT32_MAX us. At FAST (code review B-5, OPEN-WDG-B5) these are validations:
 * pclk_hz = 0 is a division by zero (library runtime dependent) and timebase >= 64 a shift beyond
 * the type, so the caller of a FAST image passes valid arguments. */
/* Level: PARAM[F] */
SPL_Status WWDG_CalcTimeoutUs(uint32_t pclk_hz, uint32_t timebase, uint32_t counter,
                              uint32_t *timeout_us);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_WWDG_H */
