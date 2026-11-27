#ifndef STM32H7_NVIC_H
#define STM32H7_NVIC_H
#include <stddef.h>
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

/* NVIC and SysTick helpers (Docs/v0.2_NVIC_CONTRACT.md). Thin wrappers over CMSIS Core 5.6; no
 * static state, no waits.
 *
 * IRQ validity (contract "Common rules", checked in this order):
 *   1. irq < 0 (device APIs), irq > NVIC_IRQ_MAX, or a number without a CMSIS IRQn_Type name
 *      (42, 64..67, 79, 123, 126, 143, 147, 148: their startup vector is 0) -> SPL_ERR_PARAM
 *   2. irq == FPU_IRQn (81)                                               -> SPL_ERR_UNSUPPORTED
 *      ERRATA ES0392 2.1.6: the FPU interrupt is not connected to NVIC line 81 (HW-010).
 *      Monitor FPU exception flags by polling FPSCR.
 *   3. other arguments (NULL outputs, priority ranges)                    -> SPL_ERR_PARAM
 * Priority APIs also accept MemoryManagement, BusFault, UsageFault, SVCall, DebugMonitor, PendSV
 * and SysTick (SHPR). NMI and HardFault have fixed priorities -> SPL_ERR_PARAM.
 *
 * Critical sections use BASEPRI (NVIC_RaiseMask / NVIC_RestoreMask). Choose the threshold equal to
 * or more urgent than the most urgent ISR that touches the protected data; do not execute SVC
 * inside a section that masks SVCall (escalates to HardFault). PRIMASK is not wrapped: use CMSIS
 * __disable_irq() / __enable_irq() when every configurable interrupt must be masked. */

#ifdef __cplusplus
extern "C"
{
#endif

/* Largest device interrupt number of STM32H743 (RM0433 19.1: up to 150 channels). */
#define NVIC_IRQ_MAX WAKEUP_PIN_IRQn

/* preempt_bits 0..4 = bits of the 4-bit priority used for the preemption (group) priority;
 * the remaining 4 - preempt_bits bits are the subpriority. One AIRCR write (VECTKEY | PRIGROUP),
 * AIRCR is not read. Call once at start-up, before priorities are programmed. */
/* Level: PARAM[F] */
SPL_Status NVIC_SetGrouping(uint32_t preempt_bits);
/* Level: PARAM[F] */
SPL_Status NVIC_GetGrouping(uint32_t *preempt_bits);

/* preempt < 2^preempt_bits, sub < 2^(4 - preempt_bits) for the CURRENT grouping. One byte write
 * (IPR or SHPR). NVIC_SysTickConfig does not set the SysTick priority (reset value 0 = most urgent,
 * never masked by NVIC_RaiseMask): set it here first. */
/* Level: PARAM[F] UNSUPPORTED[r] */
SPL_Status NVIC_SetIrqPriority(IRQn_Type irq, uint32_t preempt, uint32_t sub);
/* Level: PARAM[F] UNSUPPORTED[r] */
SPL_Status NVIC_GetIrqPriority(IRQn_Type irq, uint32_t *preempt, uint32_t *sub);

/* Single-bit W1S/W1C word writes; any context. Disable adds DSB + ISB (CMSIS) and does not clear
 * the pending bit. */
/* Level: PARAM[F] UNSUPPORTED[r] */
SPL_Status NVIC_Enable(IRQn_Type irq);
/* Level: PARAM[F] UNSUPPORTED[r] */
SPL_Status NVIC_Disable(IRQn_Type irq);
/* Level: PARAM[F] UNSUPPORTED[r] */
SPL_Status NVIC_IsEnabled(IRQn_Type irq, uint32_t *enabled);

/* SetPending: ISPR write + DSB. ClearPending (a clear API, METHOD 1.7): ICPR write, read-back of
 * the same ICPR word, DSB. The peripheral flag is not cleared: a level interrupt pends again. */
/* Level: PARAM[F] UNSUPPORTED[r] */
SPL_Status NVIC_SetPending(IRQn_Type irq);
/* Level: PARAM[F] UNSUPPORTED[r] */
SPL_Status NVIC_ClearPending(IRQn_Type irq);
/* Level: PARAM[F] UNSUPPORTED[r] */
SPL_Status NVIC_GetPending(IRQn_Type irq, uint32_t *pending);

/* Masks preemption levels >= preempt (numerically) with BASEPRI_MAX: the mask is only raised, never
 * lowered. preempt 1..2^preempt_bits - 1 (0 would mean "no mask"). *prev receives the old BASEPRI
 * for NVIC_RestoreMask. SPL_ERR_STATE in unprivileged Thread mode (MSR BASEPRI is ignored there)
 * and when the grouping has no preemption bits. Pair every call in the same context. */
/* Level: PARAM[F] STATE[F] */
SPL_Status NVIC_RaiseMask(uint32_t preempt, uint32_t *prev);
/* prev: a value returned by NVIC_RaiseMask (bits 7:4 only). */
/* Level: PARAM[F] STATE[F] */
SPL_Status NVIC_RestoreMask(uint32_t prev);

/* SysTick on the processor clock only (CLKSOURCE = 1; ES0392 2.2.4 external clock not offered).
 * reload 1..0x00FFFFFF, period reload + 1 clocks; interrupt 0/1 (TICKINT). SPL_ERR_STATE while
 * running (stop it first). The state check reads SYST_CSR, which clears COUNTFLAG. */
/* Level: PARAM[F] STATE[r] */
SPL_Status NVIC_SysTickConfig(uint32_t reload, uint32_t interrupt);
/* One write CTRL = CLKSOURCE (no read). A pending SysTick exception is not cleared. */
/* Level: - */
SPL_Status NVIC_SysTickStop(void);
/* *wrapped = 1 when the counter reached 0 at least once since the last SYST_CSR read. The read
 * clears COUNTFLAG (also on SPL_ERR_STATE): be the only reader of SYST_CSR. */
/* Level: PARAM[F] STATE[F] */
SPL_Status NVIC_SysTickPollWrap(uint32_t *wrapped);
/* Current counter value (SYST_CVR); SYST_CSR is not read, so the running state is not checked. */
/* Level: PARAM[F] */
SPL_Status NVIC_SysTickGetCurrent(uint32_t *value);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_NVIC_H */
