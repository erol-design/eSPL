/* High-resolution timer HRTIM1 driver, v0.5C core (Docs/v0.5_HRTIM_CONTRACT.md, RM0433 Rev 9
 * section 37, ES0392). Timing units A..E with two outputs each. No DLL on the H7 (no calibration,
 * no wait, no TIMEOUT). Not covered (deferred to v0.5.1): burst mode, ADC triggers, the lock
 * bits; the master timer, external events, capture, chopper, delayed protection, push-pull,
 * negative dead time, interrupts and DMA enables are out of the driver: those bits are written
 * as 0 (or kept as read) by every API. No static state. 32 bit register accesses only. The
 * caller owns: RCC_APB2ENR.HRTIMEN and the kernel clock (RCC_SetHrtimClockSource while the
 * timer clock is off), the GPIO alternate functions, the NVIC, the safe IDLE and FAULT levels
 * of the power stage and the flag handling. A running HRTIM is not protected against RCC / PWR
 * calls that change fHRTIM (the dead time in ns and the PWM frequency would change silently).
 */
#ifndef STM32H7_HRTIM_H
#define STM32H7_HRTIM_H

#include <stddef.h>
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* Timing units and outputs. Output mask bit = 2 * unit + output - 1 (OENR / ODISR / ODSR). */
#define HRTIM_TIMER_A 0U
#define HRTIM_TIMER_B 1U
#define HRTIM_TIMER_C 2U
#define HRTIM_TIMER_D 3U
#define HRTIM_TIMER_E 4U
#define HRTIM_TIMER_COUNT 5U
#define HRTIM_TIMER_BIT(t) (1U << (t))
#define HRTIM_TIMER_ALL 0x1FU
#define HRTIM_OUTPUT_BIT(t, o) (1U << ((2U * (t)) + (o) - 1U))
#define HRTIM_OUTPUT_ALL 0x3FFU

/* Set / reset sources of the crossbar (SETxyR / RSTxyR bit positions). TIMEVNT(n) n = 1..9 are the
 * events of the other units (RM Table 310). */
#define HRTIM_SRC_PER 0x00000004U
#define HRTIM_SRC_CMP1 0x00000008U
#define HRTIM_SRC_CMP2 0x00000010U
#define HRTIM_SRC_CMP3 0x00000020U
#define HRTIM_SRC_CMP4 0x00000040U
#define HRTIM_SRC_TIMEVNT(n) (1U << (11U + (n)))

/* Fault state of an output (OUTxR.FAULTy). */
#define HRTIM_FAULT_STATE_NONE 0U
#define HRTIM_FAULT_STATE_ACTIVE 1U
#define HRTIM_FAULT_STATE_INACTIVE 2U
#define HRTIM_FAULT_STATE_HIZ 3U

/* Timing unit flags (TIMxISR / TIMxICR bit positions). */
#define HRTIM_TIMFLAG_CMP1 0x0001U
#define HRTIM_TIMFLAG_CMP2 0x0002U
#define HRTIM_TIMFLAG_CMP3 0x0004U
#define HRTIM_TIMFLAG_CMP4 0x0008U
#define HRTIM_TIMFLAG_REP 0x0010U
#define HRTIM_TIMFLAG_UPD 0x0040U
#define HRTIM_TIMFLAG_CPT1 0x0080U
#define HRTIM_TIMFLAG_CPT2 0x0100U
#define HRTIM_TIMFLAG_SET1 0x0200U
#define HRTIM_TIMFLAG_RST1 0x0400U
#define HRTIM_TIMFLAG_SET2 0x0800U
#define HRTIM_TIMFLAG_RST2 0x1000U
#define HRTIM_TIMFLAG_RST 0x2000U
#define HRTIM_TIMFLAG_DLYPRT 0x4000U
#define HRTIM_TIMFLAG_ALL 0x7FDFU /* the flags HRTIM_ClearFlags accepts (bit 5 is reserved) */
/* read-only status bits of TIMxISR */
#define HRTIM_TIMSTAT_CPPSTAT 0x00010000U
#define HRTIM_TIMSTAT_IPPSTAT 0x00020000U
/* HW-171 (H753 rev V): O1STAT / O2STAT read 0 while the outputs run; O1CPY / O2CPY follow them */
#define HRTIM_TIMSTAT_O1STAT 0x00040000U
#define HRTIM_TIMSTAT_O2STAT 0x00080000U
#define HRTIM_TIMSTAT_O1CPY 0x00100000U
#define HRTIM_TIMSTAT_O2CPY 0x00200000U

/* Common flags (ISR / ICR bit positions). */
#define HRTIM_FLAG_FLT(n) (1U << ((n) - 1U))
#define HRTIM_FLAG_SYSFLT 0x00000020U
#define HRTIM_FLAG_BMPER 0x00020000U
#define HRTIM_FLAG_ALL 0x0002003FU

/* HRTIM_TimerInit: divider 1, 2, 4 (CKPSC 5, 6, 7); period 3..0xFFDF; repetition 0..255; the five
 * flags 0 / 1. */
typedef struct
{
    uint32_t divider;
    uint32_t period;
    uint32_t repetition;
    uint32_t continuous;
    uint32_t retrigger;
    uint32_t preload;
    uint32_t update_on_rep;
    uint32_t update_on_reset;
} HRTIM_TimerInitTypeDef;

/* HRTIM_OutputConfig: set / reset sources from PER, CMP1..4, TIMEVNT1..9 (no overlap between the
 * two); polarity 0 / 1 (1 = inverted); idle_level 0 / 1 (the level a disabled output goes to);
 * fault_state HRTIM_FAULT_STATE_*. */
typedef struct
{
    uint32_t set_sources;
    uint32_t reset_sources;
    uint32_t polarity;
    uint32_t idle_level;
    uint32_t fault_state;
} HRTIM_OutputTypeDef;

/* HRTIM_DeadTimeConfig: enable 0 / 1; dtg_divider 1, 2, 4, 8, 16; rising / falling 1..511. */
typedef struct
{
    uint32_t enable;
    uint32_t dtg_divider;
    uint32_t rising;
    uint32_t falling;
} HRTIM_DeadTimeTypeDef;

/* HRTIM_FaultInputConfig: source 0 pin / 1 comparator (FLT1, FLT2 only); polarity 0 low / 1 high
 * active; filter 0..15; arm 1 switches the input on, 0 switches it off (a zeroed structure arms
 * nothing). Caller duty (CCL-2 GPIO-03): assign EVERY field of this and of every other init structure of this library (all of them
 * are validated field by field at FULL level only, and an uninitialised structure cannot be told apart from a chosen value). */
typedef struct
{
    uint32_t source;
    uint32_t polarity;
    uint32_t filter;
    uint32_t arm;
} HRTIM_FaultInputTypeDef;

/* RCC-36 .. RCC-38 live in stm32h7_rcc.h. */

/* HR-1. TIMxCR (whole), PERxR, REPxR, CNTxR = 0, in that order: the divider is written before the
 * counters and a stopped counter keeps its old value otherwise. No CMPyxR, no update. PARAM:
 * timer above 4, NULL, divider not 1 / 2 / 4, period outside 3..0xFFDF, repetition above 255, a
 * flag above 1, continuous with retrigger, one-shot with update_on_rep and without
 * update_on_reset (no update would ever come). STATE: the HRTIM bus clock off; the unit running
 * (TxCEN = 1). With preload = 1 the values are active only after HRTIM_GenerateUpdate or the
 * chosen update event. Caller: fHRTIM, the equal dividers of the units that use TIMEVNT events,
 * the restart sequence DisableOutputs, StopCounter, TimerInit. */
/* Level: PARAM[F] STATE[F,r] */
SPL_Status HRTIM_TimerInit(uint32_t timer, const HRTIM_TimerInitTypeDef *cfg);
/* HR-2. PERxR = period. PARAM: timer, period outside 3..0xFFDF. STATE: bus clock off. STATE for a
 * smaller period than the current one when the unit runs and the new value could become active
 * with the counter above it (PREEN = 0, or PREEN = 1 without update_on_rep / update_on_reset), or
 * when the unit is stopped with CNTxR above the new period. Larger periods are free. */
/* Level: PARAM[F] STATE[F,r] */
SPL_Status HRTIM_SetPeriod(uint32_t timer, uint32_t period);
/* HR-3. CMPyxR = value (unit 1..4). PARAM: timer, unit, value outside 3..0xFFDF. STATE: bus clock
 * off. CMP above PER is accepted (no match: the compare is parked, 100 percent duty with a
 * set at PER and a reset at the compare). */
/* Level: PARAM[F] STATE[F] */
SPL_Status HRTIM_SetCompare(uint32_t timer, uint32_t unit, uint32_t value);
/* HR-4. SETxyR, RSTxyR, then OUTxR (the fields of this output; the other output and DTEN kept;
 * DLYPRT, CHP, DIDL, IDLEM are written 0). Not accepted as sources: SST / SRT (use
 * HRTIM_SetOutputLevel), RESYNC, master, external events, UPDATE. PARAM: timer, output 1..2, NULL,
 * a source outside PER / CMP1..4 / TIMEVNT1..9, the same source in set and reset, polarity or
 * idle_level above 1, fault_state above 3. STATE: bus clock off; output 2 sources while DTEN = 1;
 * the unit running; a fault routed to the unit (FLTxR); BMCR.BME = 1; the output enabled or in
 * the FAULT state (R); DTEN = 1 with idle level 1 or an ACTIVE fault state on either output (the
 * IDLE / FAULT level is driven without dead time). An output with a fault state other than NONE
 * also answers the system fault. Caller: the IDLE level is safe for the power stage. */
/* Level: PARAM[F,r] STATE[F,r] */
SPL_Status HRTIM_OutputConfig(uint32_t timer, uint32_t output, const HRTIM_OutputTypeDef *cfg);
/* HR-5. enable = 1: DTxR (rising, falling, DTPRSC; signs and lock bits 0) then OUTxR.DTEN = 1;
 * enable = 0: only DTEN = 0 (the dead time is removed). No hidden update: with PREEN = 1 call
 * HRTIM_GenerateUpdate, else the active dead time stays 0. PARAM: timer, NULL, enable above 1,
 * divider not 1 / 2 / 4 / 8 / 16 (enable = 1), rising or falling outside 1..511 (enable = 1).
 * STATE: bus clock off; the unit running; an output of the unit enabled (R); a DTxR lock bit
 * set; BMCR.BME = 1; enable = 1 with idle level 1 or an ACTIVE fault state on either output;
 * enable = 1 with set / reset sources on output 2. Caller: dead time against the real tHRTIM and
 * the switch timing; below 3 tHRTIM the narrow pulse rules of RM 37.3.13 apply; the complementary
 * start state with HRTIM_SetOutputLevel. */
/* Level: PARAM[F,r] STATE[F,r] */
SPL_Status HRTIM_DeadTimeConfig(uint32_t timer, const HRTIM_DeadTimeTypeDef *cfg);
/* HR-6. SETxyR |= SST (active = 1) or RSTxyR |= SRT (active = 0): one software set / reset of the
 * output level; the sources are kept. Works on a stopped unit (prepositioning). PARAM: timer,
 * output, active above 1. STATE: bus clock off; DTEN = 1 with output 2. Caller: a stopped unit's
 * output is connected to its last RUN level by HRTIM_EnableOutputs: set the start level first. */
/* Level: PARAM[F] STATE[F] */
SPL_Status HRTIM_SetOutputLevel(uint32_t timer, uint32_t output, uint8_t active);
/* HR-7. Fault input 1..5: FLTINRx fields (polarity, source, filter) with the input off, then
 * FLTnE = 1 when arm = 1 and a read back (ERR_HW if the input did not switch on). arm = 0 only
 * switches an armed input off (the other fields are not written). PARAM: fault outside 1..5, NULL,
 * source / polarity / arm above 1, filter above 15, comparator source on FLT3..5. STATE: bus clock
 * off; the input locked (FLTnLCK); an armed input with arm = 1 (switch it off first); a unit that
 * routes the input (FLTxR). The lock bits are never written. Caller: HRTIM_SetFaultSampling
 * before any input is armed, the input pin AF, the comparator for source = 1, the filter delay. */
/* Level: PARAM[F,r] STATE[F,r] HW[r] */
SPL_Status HRTIM_FaultInputConfig(uint32_t fault, const HRTIM_FaultInputTypeDef *cfg);
/* HR-8. FLTSD = div (0..3: fHRTIM, /2, /4, /8). PARAM: div above 3. STATE: bus clock off; any
 * fault input armed (FLTnE). */
/* Level: PARAM[F] STATE[F,r] */
SPL_Status HRTIM_SetFaultSampling(uint32_t div);
/* HR-9. FLTxR = fault_mask (FLTnEN). PARAM: timer, fault_mask above 0x1F. STATE: bus clock off;
 * FLTxR locked; an output of the unit enabled (R); a mask bit whose input is not armed; a
 * nonzero mask while both outputs have fault state NONE; a nonzero mask with DTEN = 1 while an
 * output has fault state NONE. The system fault closes every output with a fault state other than
 * NONE, routed or not. */
/* Level: PARAM[F,r] STATE[F,r] */
SPL_Status HRTIM_FaultRouteConfig(uint32_t timer, uint32_t fault_mask);
/* HR-17 / HR-18. CR1.TxUDIS cleared / set for the units of timer_mask (1..0x1F); MUDIS is not
 * written. PARAM: timer_mask outside 1..0x1F. STATE: bus clock off. */
/* Level: PARAM[F] STATE[F] */
SPL_Status HRTIM_EnableUpdates(uint32_t timer_mask);
/* Level: PARAM[F] STATE[F] */
SPL_Status HRTIM_DisableUpdates(uint32_t timer_mask);
/* HR-19. CR2 = TxSWU of the units (a trigger: one store, never read back). PARAM: timer_mask
 * outside 1..0x1F. STATE: bus clock off; a unit in the mask that runs with PREEN = 1 and a period
 * below its counter (the new period would become active under the counter). No other API calls
 * this. */
/* Level: PARAM[F] STATE[F,r] */
SPL_Status HRTIM_GenerateUpdate(uint32_t timer_mask);
/* HR-20. CR2 = TxRST of the units (the counter reset; starts a one-shot unit). PARAM: timer_mask
 * outside 1..0x1F. STATE: bus clock off; a unit in the mask that is stopped (the request would be
 * ignored). */
/* Level: PARAM[F] STATE[F] */
SPL_Status HRTIM_GenerateCounterReset(uint32_t timer_mask);
/* HR-21. MCR |= TxCEN of the units. PARAM: timer_mask outside 1..0x1F. STATE: bus clock off;
 * TxUDIS or MUDIS set for a unit in the mask; a stopped unit in the mask with CNTxR above PERxR;
 * DTEN = 1 with DTRx or DTFx = 0; a unit that uses TIMEVNT sources while the units that run or
 * start have different dividers. Caller: at least 8 fHRTIM cycles between changes of one TxCEN. */
/* Level: PARAM[F] STATE[F,r] */
SPL_Status HRTIM_StartCounter(uint32_t timer_mask);
/* HR-22. MCR &= ~TxCEN of the units. STATE: bus clock off; an output of a unit in the mask is
 * enabled (R): the output would freeze at its last RUN level (HRTIM_DisableOutputs first). */
/* Level: PARAM[F] STATE[F,r] */
SPL_Status HRTIM_StopCounter(uint32_t timer_mask);
/* HR-23. OENR = mask (a set-only store). PARAM: mask outside 1..0x3FF. STATE: bus clock off; a
 * fault flag set that a unit of the mask routes, or SYSFLT with an output of the mask that has a
 * fault state (R: clear the flag after the cause is gone). The result is not read back: with a
 * permanent fault the output stays in FAULT and the call returns OK; the status is
 * HRTIM_GetOutputStatus, read twice after at least N fHRTIM cycles (the first read can show
 * OENR = 1 before the write reached the kernel clock domain). */
/* Level: PARAM[F] STATE[F,r] */
SPL_Status HRTIM_EnableOutputs(uint32_t mask);
/* HR-24. ODISR = mask: the outputs go to their IDLE level at once; always accepted (the
 * emergency shut down; ISR-safe). PARAM: mask outside 1..0x3FF. STATE: bus clock off. An output
 * with an active IDLE level conducts after this call. */
/* Level: PARAM[F] STATE[F] */
SPL_Status HRTIM_DisableOutputs(uint32_t mask);
/* HR-25. *run = OENR, *fault = ODSR & ~OENR (outputs in the FAULT state; the rest are IDLE), both
 * masked to 10 bits, written only on OK. PARAM: NULL. STATE: bus clock off. ISR-safe. With
 * OENR = 1 and ODSR = 1 during the transition the fault bit reads 0. */
/* Level: PARAM[F] STATE[F] */
SPL_Status HRTIM_GetOutputStatus(uint32_t *run, uint32_t *fault);
/* HR-26. *flags = TIMxISR (including the status bits 16..21). PARAM: timer, NULL. STATE: bus
 * clock off. ISR-safe. */
/* Level: PARAM[F] STATE[F] */
SPL_Status HRTIM_GetFlags(uint32_t timer, uint32_t *flags);
/* HR-27. TIMxICR = flags, then TIMxISR is read back. PARAM: timer, flags empty or outside
 * HRTIM_TIMFLAG_ALL. STATE: bus clock off. ISR-safe. */
/* Level: PARAM[F] STATE[F] */
SPL_Status HRTIM_ClearFlags(uint32_t timer, uint32_t flags);
/* HR-28. *flags = ISR (FLT1..5, SYSFLT, BMPER). PARAM: NULL. STATE: bus clock off. ISR-safe. */
/* Level: PARAM[F] STATE[F] */
SPL_Status HRTIM_GetCommonFlags(uint32_t *flags);
/* HR-29. ICR = flags, then ISR is read back. PARAM: flags empty or outside HRTIM_FLAG_ALL. STATE:
 * bus clock off. Clearing a fault flag does not enable the outputs. ISR-safe. */
/* Level: PARAM[F] STATE[F] */
SPL_Status HRTIM_ClearCommonFlags(uint32_t flags);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_HRTIM_H */
