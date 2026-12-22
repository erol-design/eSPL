/* Extended interrupt and event controller EXTI driver, v0.5B slice 1
 * (Docs/v0.5_EXTI_RTC_CONTRACT.md, RM0433 Rev 9 section 20, ES0392 2.18.2). Lines 0..88 in three
 * banks (line >> 5U, line & 31). The CPU (Cortex-M7) masks IMR / EMR / PR are the only masks
 * written; the D3 pending registers (D3PMR / D3PCR) are never written (provisional U-7). No static
 * state, no waits. 32 bit accesses only. Line classes (RM Table 150, read from the page images):
 * configurable (edge detector, SWIER, PR), direct (mask only), and unsupported: the reserved lines
 * 45, 46, 77..84, 88, whose register bits exist in the file but whose source the RM does not name.
 */
#ifndef STM32H7_EXTI_H
#define STM32H7_EXTI_H

#include <stddef.h>
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

#ifdef __cplusplus
extern "C"
{
#endif

typedef enum
{
    EXTI_TRIGGER_NONE = 0U,
    EXTI_TRIGGER_RISING = 1U,
    EXTI_TRIGGER_FALLING = 2U,
    EXTI_TRIGGER_BOTH = 3U
} EXTI_Trigger;

/* mode bits: interrupt (IMR) and / or event (EMR); 0 is refused (an edge with both masks off could
 * wake the D3 domain without the CPU). */
#define EXTI_MODE_INTERRUPT 0x1U
#define EXTI_MODE_EVENT 0x2U

#define EXTI_LINE_PVD_AVD 16U
#define EXTI_LINE_RTC_ALARM 17U
#define EXTI_LINE_RTC_TAMP_STAMP 18U
#define EXTI_LINE_RTC_WAKEUP 19U
#define EXTI_LINE_COMP1 20U
#define EXTI_LINE_COMP2 21U

/* EXTI-1. Configurable line: RTSR / FTSR (the edges), then IMR / EMR (the masks); direct line: IMR
 * / EMR only. PR is not cleared and D3PMR / D3PCR are not written. PARAM: line above 88, trigger
 * above 3, mode 0 or above 3, a direct line with an edge, a configurable line without an edge.
 * UNSUPPORTED: the reserved lines 45, 46, 77..84, 88. STATE: a configurable line that is on (IMR or
 * EMR set) with a configuration that differs from the one asked (a changed edge setting loses an
 * edge and clears PR, RM 20.5.2; DisableLine first). The same configuration is OK without a write
 * (also with PR set). Lines whose NVIC column is "no" (49, 51, 61..76, 87): the interrupt mode only
 * enables the CPU wake-up request. RTC lines 17 / 18 / 19: rising edge, interrupt mode. Caller: the
 * GPIO input mode and SYSCFG_SetExtiSource (lines 0..15), the NVIC, no glitch on the input while an
 * edge is enabled. */
/* Level: PARAM[F] STATE[F] UNSUPPORTED[F] */
SPL_Status EXTI_LineConfig(uint32_t line, EXTI_Trigger trigger, uint32_t mode);
/* EXTI-2. IMR and EMR bits are cleared first (the CPU is no longer notified), then the RTSR / FTSR
 * bits of a configurable line. PR, SWIER and D3PMR / D3PCR are untouched. RM0433 20.6.21 says a
 * CPUPR bit is also cleared "by changing the sensitivity of the edge detector", but on the board
 * the pending bit stayed set after this call (HW-141, 2026-11-21): call EXTI_ClearPending.
 * Direct line: the masks only. Idempotent. PARAM: line above 88. UNSUPPORTED: reserved lines. */
/* Level: PARAM[F] UNSUPPORTED[F] */
SPL_Status EXTI_DisableLine(uint32_t line);
/* EXTI-3. SWIER = the one bit of the line (a direct store, no read-modify-write; the hardware
 * clears it). PARAM: line above 88, a direct line (no software trigger). UNSUPPORTED: reserved
 * lines. STATE: an edge not enabled or the line masked (RM 20.5.5: enable the edge, unmask, then
 * trigger: otherwise the request would be ignored silently). ISR-safe. */
/* Level: PARAM[F] STATE[F] UNSUPPORTED[F] */
SPL_Status EXTI_GenerateEvent(uint32_t line);
/* EXTI-4. *pending = PR bit (no side effect; written only on OK). PARAM: pending NULL, line above
 * 88, a direct line (no pending bit). UNSUPPORTED: reserved lines. PR has no defined reset value:
 * clear it before first use. A configurable line with IMR = 0 and EMR = 1 never sets PR. ISR-safe.
 */
/* Level: PARAM[F] UNSUPPORTED[F] */
SPL_Status EXTI_IsPending(uint32_t line, uint8_t *pending);
/* EXTI-5. PR = the one bit (rc_w1: only that bit; a zero keeps the others), then PR is read back
 * (METHOD 1.7). Always OK: a PR that reads 1 again means a new edge. In an RTC ISR call it before
 * the RTC flag checks (ES0392 2.18.2). Same PARAM / UNSUPPORTED rules as EXTI_IsPending. ISR-safe.
 */
/* Level: PARAM[F] UNSUPPORTED[F] */
SPL_Status EXTI_ClearPending(uint32_t line);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_EXTI_H */
