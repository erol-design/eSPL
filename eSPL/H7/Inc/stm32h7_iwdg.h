#ifndef STM32H7_IWDG_H
#define STM32H7_IWDG_H
#include <stddef.h>
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

/* Independent watchdog IWDG1 (RM0433 Rev 9 section 45, Docs/v0.4B_CRC_WDG_CONTRACT.md). One
 * instance, so the APIs take no instance. The watchdog runs from LSI (no RCC bus clock bit; LSI is
 * forced on once the IWDG runs). No static state, no waits.
 *
 * IWDG_Start is Irreversible (until a system reset; RM0433 45.3.1: once running the IWDG cannot be
 * stopped) and needs the confirmation key IWDG_START_CONFIRM at every check level. 0xCCCC is
 * written only by IWDG_Start; there is no generic key write API. IWDG_KR is write-only: it is
 * never read.
 *
 * Caller duties: feed from thread context only, never from an ISR or a function an ISR calls
 * (CCL-2 WDG-02a / 02b); feed only on progress evidence (WDG-03 / WDG-10); the longest operation
 * without a feed must be shorter than the shortest timeout (WDG-11); first feed within 0.4875 s
 * of IWDG_Start (first period: counter from 0xFFF, PR = /4, LSI max 33.6 kHz); a key sequence
 * 0x5555 -> PR / RLR / WINR is broken by any other KR write (an ISR feed): use IWDG_CheckConfig;
 * DBGMCU_SetFreeze(DBGMCU_FREEZE_IWDG1, 1) in development builds; IWDG_PollUpdate must be OK before
 * Stop / Standby entry; a bound for IWDG_PollUpdate (a few ms, below the first period) is the
 * caller's. In the hardware watchdog option (IWDG1_SW = 0, see IWDG_GetOptionStatus) the IWDG runs
 * from power-on and the boot code owns the first feed. The window counter cannot be read: the
 * feed time (CCL-2 WDG-08) and the 1-count margin at the window boundary (HW-049) are the
 * caller's. ES0392 2.2.20 (unstable LSI with RTC / LSE CSS): the timeout can be shorter, see the
 * contract Errata table. No ES0392 item names the IWDG or the CRC.
 *
 * Provisional user decisions (contract D-1..D-8, not yet decided): range checks of the Start
 * parameters are validations (FULL only; D-2 option B), so at FAST a reload of 0 or a prescaler
 * above 7 reaches the registers and the permanent result is the caller's; the key / BUSY checks
 * stay at every level. No critical section around the key sequences (D-3). Hardware watchdog mode
 * does not reject IWDG_Start (D-7). Names Refresh and CheckConfig are provisional (D-8). */

#ifdef __cplusplus
extern "C"
{
#endif

/* Confirmation key of IWDG_Start ('IWDG'). */
#define IWDG_START_CONFIRM 0x49574447UL

#define IWDG_PRESCALER_MAX 7U /* PR[2:0]; 6 and 7 both divide by 256 */
#define IWDG_RELOAD_MAX 0xFFFU
#define IWDG_WINDOW_OFF 0xFFFU /* WINR reset value: window disabled */

/* LSI limits (DS12110 Rev 11 Table 136 / 39, T_J <= 125 C). The shortest timeout is computed with
 * IWDG_LSI_MAX_HZ, the longest with IWDG_LSI_MIN_HZ (CCL-2 WDG-09 / WDG-11). */
#define IWDG_LSI_MIN_HZ 29400UL
#define IWDG_LSI_NOMINAL_HZ 32000UL
#define IWDG_LSI_MAX_HZ 33600UL

/* IWDG_CalcTimeoutUs end selector (the count end is documented inconsistently, RM0433 45.2 vs
 * 45.3.1, OPEN-4 / HW-050): SHORTEST counts RL steps, LONGEST counts RL + 1. */
#define IWDG_TIMEOUT_SHORTEST 0U
#define IWDG_TIMEOUT_LONGEST 1U

/* Read from FLASH_OPTSR_CUR (RM0433 4.9.8). */
typedef struct
{
    uint8_t hardware_mode;  /* 1: IWDG1_SW = 0, the IWDG starts at power-on */
    uint8_t run_in_stop;    /* 1: counts in Stop (IWDG_FZ_STOP = 1) */
    uint8_t run_in_standby; /* 1: counts in Standby (IWDG_FZ_SDBY = 1) */
    uint8_t reserved;       /* 0 */
} IWDG_OptionStatus;

/* IWDG-1: KR = 0xCCCC, KR = 0x5555, PR, RLR (RM0433 45.3.3 order). The counter is not reloaded, SR
 * is not waited for, the window is not written (IWDG_SetWindow). Irreversible (until reset),
 * repeated calls repeat the writes. PARAM: wrong confirm key (every level, nothing written);
 * prescaler > 7, reload 0 or > 0xFFF. BUSY: IWDG_SR has a PVU / RVU / WVU bit set (every level; the
 * previous update is running, retry after IWDG_PollUpdate). Recovery: BUSY -> IWDG_PollUpdate,
 * retry. */
/* Level: PARAM[F,r] BUSY[r] */
SPL_Status IWDG_Start(uint32_t prescaler, uint32_t reload, uint32_t confirm);
/* IWDG-2: KR = 0x5555, PR, RLR. The counter is not reloaded; the new prescaler may act on the
 * running counter at once (HW-060), so after a smaller divider feed as soon as IWDG_PollUpdate is
 * OK. PARAM: prescaler > 7, reload 0 or > 0xFFF. BUSY: IWDG_SR != 0. */
/* Level: PARAM[F] BUSY[r] */
SPL_Status IWDG_SetPrescalerReload(uint32_t prescaler, uint32_t reload);
/* IWDG-3: KR = 0x5555, WINR. Side effect: the hardware reloads the counter with RLR (RM0433
 * 45.3.3). IWDG_WINDOW_OFF closes the window feature. PARAM: window 0 or > 0xFFF. BUSY:
 * IWDG_SR != 0. */
/* Level: PARAM[F] BUSY[r] */
SPL_Status IWDG_SetWindow(uint32_t window);
/* IWDG-4: KR = 0xAAAA, reloads the counter and locks PR / RLR / WINR again. Always OK. */
/* Level: - */
SPL_Status IWDG_Refresh(void);
/* IWDG-5: SPL_BUSY while a PVU / RVU / WVU bit is set, else OK. Pure read. */
/* Level: BUSY[r] */
SPL_Status IWDG_PollUpdate(void);
/* IWDG-6: reads PR / RLR / WINR back and compares: a write ignored by a broken key sequence is
 * SPL_ERR_HW (nothing written or cleared; recovery: IWDG_PollUpdate OK, repeat the Set call). Equal
 * old and new values cannot be told apart (harmless). PARAM: prescaler > 7, reload or window 0 or
 * > 0xFFF. BUSY: IWDG_SR != 0 (the registers read valid only with all xVU = 0). */
/* Level: PARAM[F] HW[r] BUSY[r] */
SPL_Status IWDG_CheckConfig(uint32_t prescaler, uint32_t reload, uint32_t window);
/* IWDG-7: *st from FLASH_OPTSR_CUR (read only, no FLASH driver call). Written on OK only. */
/* Level: PARAM[F] */
SPL_Status IWDG_GetOptionStatus(IWDG_OptionStatus *st);
/* IWDG-8: *timeout_us = divider * n * 1e6 / lsi_hz, divider = 4 << min(prescaler, 6), n = reload
 * (IWDG_TIMEOUT_SHORTEST) or reload + 1 (IWDG_TIMEOUT_LONGEST). Pure calculation. PARAM: prescaler
 * > 7, reload 0 or > 0xFFF, lsi_hz 0, end > 1, NULL output, result above UINT32_MAX us. At FAST
 * (code review B-5, OPEN-WDG-B5) lsi_hz = 0 is a division by zero: the caller of a FAST image
 * passes valid arguments. */
/* Level: PARAM[F] */
SPL_Status IWDG_CalcTimeoutUs(uint32_t prescaler, uint32_t reload, uint32_t lsi_hz, uint32_t end,
                              uint32_t *timeout_us);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_IWDG_H */
