/* Low-power timer LPTIM1..LPTIM5 driver, v0.5A (Docs/v0.5_TIM_LPTIM_CONTRACT.md, RM0433 Rev 9
 * section 43, ES0392 2.17.1 .. 2.17.3).
 * No static state, no waits (METHOD 1.2): the write confirmation of ARR / CMP is polled with a
 * caller-owned LPTIM_SyncTypeDef and the caller bounds every poll. 32 bit register accesses only.
 * The caller owns the bus clock (RCC_EnablePeriphClock) and the kernel clock
 * (RCC_SetLptimKernelSource; LSE / LSI must be ready). Provisional decisions of the contract (U-n)
 * are marked "provisional". */
#ifndef STM32H7_LPTIM_H
#define STM32H7_LPTIM_H

#include <stddef.h>
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* clock_source 0 internal / 1 external (CKSEL: Input1 is then also the kernel clock; the first five
 * edges after ENABLE are lost); clock_polarity 0 rising, 1 falling, 2 both (3 is not allowed);
 * clock_filter, trigger_filter 0..3 (1, 2, 4, 8 samples); prescaler 0..7 (1 .. 128); trigger_source
 * 0..7 (TRIGSEL), trigger_edge 0 software, 1 rising, 2 falling, 3 both (TRIGEN); timeout, set_once
 * (WAVE), output_inverted (WAVPOL), preload, count_external (COUNTMODE), encoder 0 / 1; in1_select,
 * in2_select 0..3 (CFGR2). */
typedef struct
{
    uint32_t clock_source;
    uint32_t clock_polarity;
    uint32_t clock_filter;
    uint32_t trigger_filter;
    uint32_t prescaler;
    uint32_t trigger_source;
    uint32_t trigger_edge;
    uint32_t timeout;
    uint32_t set_once;
    uint32_t output_inverted;
    uint32_t preload;
    uint32_t count_external;
    uint32_t encoder;
    uint32_t in1_select;
    uint32_t in2_select;
} LPTIM_InitTypeDef;

/* Caller owned write bookkeeping of ARR / CMP: zero before first use and after LPTIM_Disable. */
typedef struct
{
    uint32_t arr_pending;
    uint32_t cmp_pending;
} LPTIM_SyncTypeDef;

#define LPTIM_START_CONTINUOUS 0U /* CNTSTRT */
#define LPTIM_START_SINGLE                                                                         \
    1U /* SNGSTRT: a request while a single count runs is ignored by the hardware */

/* ISR / ICR flags and IER enables (same bit positions). UP / DOWN: LPTIM1 and LPTIM2 only. */
#define LPTIM_FLAG_CMPM 0x01U
#define LPTIM_FLAG_ARRM 0x02U
#define LPTIM_FLAG_EXTTRIG 0x04U
#define LPTIM_FLAG_CMPOK 0x08U
#define LPTIM_FLAG_ARROK 0x10U
#define LPTIM_FLAG_UP 0x20U
#define LPTIM_FLAG_DOWN 0x40U
#define LPTIM_IT_CMPM 0x01U
#define LPTIM_IT_ARRM 0x02U
#define LPTIM_IT_EXTTRIG 0x04U
#define LPTIM_IT_CMPOK 0x08U
#define LPTIM_IT_ARROK 0x10U
#define LPTIM_IT_UP 0x20U
#define LPTIM_IT_DOWN 0x40U

/* LP-1. CFGR2 (LPTIM1 / 2: IN1SEL, IN2SEL; LPTIM3: IN1SEL; LPTIM4 / 5: not written), then CFGR
 * (every field, reserved bits 0). IER, ARR, CMP, CR are kept. PARAM: instance, cfg, every range;
 * trigger_edge with a trigger_source the instance does not connect (LPTIM3 {1, 6, 7}, LPTIM4 {2, 6,
 * 7}, LPTIM5 {5, 6, 7}); external clock with both edges; encoder on LPTIM3..5, without the external
 * clock, with a prescaler or together with count_external (a stricter choice, OPEN-LP-10); timeout
 * without a trigger; count_external with the internal clock and a prescaler; an external input on
 * LPTIM4 / 5 or LPTIM3 with IN1SEL 0 / 3 (not connected); in1_select / in2_select outside the
 * instance sets. STATE: bus clock off; ENABLE = 1. Caller: output_inverted (WAVPOL) changes the
 * LPTIM_OUT level at once, also with ENABLE = 0; filters need an internal clock first; encoder
 * inputs at most the kernel clock / 4. */
/* Level: PARAM[F] STATE[F] */
SPL_Status LPTIM_Init(LPTIM_TypeDef *lptim, const LPTIM_InitTypeDef *cfg);
/* LP-2. IER = mask. PARAM: mask outside the instance set (LPTIM1 / 2: 0x7F, LPTIM3..5: 0x1F).
 * STATE: bus clock off; ENABLE = 1 (IER is written with ENABLE = 0 only); a flag of mask already
 * set (R: an enable bit set while its flag is set raises no interrupt). Clear stale flags first
 * (ES0392 2.17.2). */
/* Level: PARAM[F] STATE[F,r] */
SPL_Status LPTIM_InterruptConfig(LPTIM_TypeDef *lptim, uint32_t mask);
/* LP-3. CR = ENABLE (a direct store; RSTARE is write-only and 0 is written). Wait two counter
 * clocks before a start or counter command (LP-5). */
/* Level: PARAM[F] STATE[F] */
SPL_Status LPTIM_Enable(LPTIM_TypeDef *lptim);
/* LP-4. ES0392 2.17.1: ENABLE is never cleared by software; every call resets the whole peripheral
 * through the RCC (RCC_AssertPeriphReset, then RCC_ReleasePeriphReset): all registers return to
 * their reset values (provisional U-12 B, approved safe-stop path of METHOD 1.14, extended: the RCC
 * error codes stay visible). An RCC error is returned as is; with Assert done and Release failed
 * the LPTIM stays in reset (recover with RCC_ReleasePeriphReset). A running count or PWM is cut and
 * the configuration is lost; LPTIM_OUT is not guaranteed afterwards. Caller: zero every
 * LPTIM_SyncTypeDef in use. */
/* Level: PARAM[F] STATE[F] */
SPL_Status LPTIM_Disable(LPTIM_TypeDef *lptim);
/* LP-5. CR = ENABLE | CNTSTRT or SNGSTRT (a direct store). STATE: bus clock off; ENABLE = 0 (the
 * hardware discards the command); LPTIM_START_SINGLE with the encoder mode. A single start while a
 * single count runs is ignored by the hardware and cannot be refused here (the call returns OK):
 * start the next single count only after ARRM. OK does not prove that the counter started (two
 * counter clocks after ENABLE, three kernel clocks after the command). */
/* Level: PARAM[F] STATE[F] */
SPL_Status LPTIM_Start(LPTIM_TypeDef *lptim, uint32_t mode);
/* LP-6 / LP-7. ARR / CMP write with confirmation. PARAM: sync NULL; arr 0 or above 0xFFFF; cmp
 * above 0xFFFF; arr not above CMP / cmp not below ARR (against the registers; the order of two
 * changes is the caller's: grow ARR first, shrink CMP first). STATE: bus clock off; ENABLE = 0 (ARR
 * / CMP are written with ENABLE = 1 only); IER != 0 without the matching OKIE bit (ARROKIE for ARR,
 * CMPOKIE for CMP: an OK flag without its enable cannot be cleared with ICR, ES0392 2.17.2); a
 * smaller ARR with PRELOAD = 0 (the counter may be above the new value and count a full range); IER
 * != 0 with the OK flag already set and nothing pending (stale confirmation, R). BUSY (R): a write
 * still pending (IER != 0: always; IER == 0: ARROK / CMPOK not yet set). Polling mode (IER == 0):
 * ICR clears the OK flag, then the value is written. Interrupt mode (IER != 0): only the value is
 * written, the confirmation and the flag clear are LPTIM_PollWrite from the LPTIM ISR.
 * sync->arr_pending / cmp_pending = 1 after the write. Caller: ES0392 2.17.3 (CMPM / ARRM / PWM one
 * kernel clock late; no 0 % and 100 % PWM: CMP = wanted - 1). */
/* Level: PARAM[F] STATE[F,r] BUSY[r] */
SPL_Status LPTIM_SetAutoReload(LPTIM_TypeDef *lptim, LPTIM_SyncTypeDef *sync, uint32_t arr);
/* Level: PARAM[F] STATE[F,r] BUSY[r] */
SPL_Status LPTIM_SetCompare(LPTIM_TypeDef *lptim, LPTIM_SyncTypeDef *sync, uint32_t cmp);
/* LP-8. ISR-safe. Interrupt mode (IER != 0): every set ARROK / CMPOK flag with its IER bit is
 * cleared with ICR (then ISR is read back) and only then the matching pending field is cleared;
 * call it from the LPTIM ISR only (an ICR write outside the ISR breaks ES0392 2.17.2). Polling mode
 * (IER == 0): a pending write whose OK flag is set is confirmed, the flags are left (the next write
 * clears them). OK: nothing pending, BUSY: a write is still pending. The caller bounds the polling
 * loop (with CKSEL = 1 and no clock edge the confirmation never comes: report "no input clock", not
 * a driver error). */
/* Level: PARAM[F] BUSY[r] */
SPL_Status LPTIM_PollWrite(LPTIM_TypeDef *lptim, LPTIM_SyncTypeDef *sync);
/* LP-9. Reads CNT up to three times (asynchronous counter): OK with the value when two consecutive
 * reads agree, BUSY when all three differ (R). *count only on OK. */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status LPTIM_ReadCounter(LPTIM_TypeDef *lptim, uint32_t *count);
/* LP-10. CR = ENABLE | COUNTRST. STATE: bus clock off; ENABLE = 0. BUSY (R): COUNTRST still 1 (not
 * yet cleared by the hardware). The reset shows three kernel clocks later; the counter may count a
 * few more in between. */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status LPTIM_GenerateCounterReset(LPTIM_TypeDef *lptim);
/* LP-11. *flags = ISR & instance mask; no side effect, ISR-safe. */
/* Level: PARAM[F] STATE[F] */
SPL_Status LPTIM_GetFlags(LPTIM_TypeDef *lptim, uint32_t *flags);
/* LP-12. ICR = flags (write one to clear, a direct store), then ISR is read back (METHOD 1.7).
 * PARAM: flags empty or outside the instance mask. STATE: bus clock off; IER != 0 with a flag whose
 * IER bit is not set (ES0392 2.17.2: with an interrupt enabled only a flag with its enable may be
 * cleared). From the LPTIM ISR only while an interrupt is enabled. */
/* Level: PARAM[F] STATE[F] */
SPL_Status LPTIM_ClearFlags(LPTIM_TypeDef *lptim, uint32_t flags);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_LPTIM_H */
