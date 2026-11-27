/* General purpose / advanced timer TIM1..TIM8, TIM12..TIM17 driver, v0.5A slice 1
 * (Docs/v0.5_TIM_LPTIM_CONTRACT.md, RM0433 Rev 9 sections 38..41).
 * Slice 1: TIM-1..TIM-6, TIM-9, TIM-11, TIM-23, TIM-25..TIM-28. Slice 2: output compare, input
 * capture, capture read, master trigger, break / dead time / main output, dead time code (TIM-7,
 * 8, 12, 16, 18..22). Slice 3: input selection, encoder, slave mode, DMA requests and DMA burst
 * (TIM-13, 14, 15, 29, 30). Provisional decisions of the
 * contract (U-n) are marked "provisional". No static state, no waits (METHOD 1.2). All validations
 * happen before the first register write. 32 bit register accesses only. The caller owns the bus
 * clock (RCC_EnablePeriphClock, read back) and the core clock choice (RCC_GetTimerKernelClock). */
#ifndef STM32H7_TIM_H
#define STM32H7_TIM_H

#include <stddef.h>
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* TIM_InitTypeDef.counter_mode (CR1.DIR / CR1.CMS); UP only on instances without a direction. */
#define TIM_COUNTER_UP 0U
#define TIM_COUNTER_DOWN 1U
#define TIM_COUNTER_CENTER1 2U
#define TIM_COUNTER_CENTER2 3U
#define TIM_COUNTER_CENTER3 4U
/* TIM_InitTypeDef.update_source (CR1.URS). */
#define TIM_UPDATE_ANY 0U      /* overflow, UG, slave */
#define TIM_UPDATE_OVERFLOW 1U /* overflow only: UG does not set UIF */

/* prescaler 0..0xFFFF; period = ARR (the counter counts period + 1 values), 1..0xFFFF, TIM2 / TIM5
 * 1..0xFFFFFFFF; repetition 0 on instances without RCR, TIM1 / 8 0..0xFFFF, TIM15 / 16 / 17
 * 0..0xFF; counter_mode TIM_COUNTER_*; clock_division 0..2 (CR1.CKD); the four flags 0 / 1. */
typedef struct
{
    uint32_t prescaler;
    uint32_t period;
    uint32_t repetition;
    uint32_t counter_mode;
    uint32_t clock_division;
    uint32_t auto_reload_preload;
    uint32_t one_pulse;
    uint32_t update_source;
    uint32_t uif_remap;
} TIM_InitTypeDef;

typedef struct
{
    uint32_t count;    /* CNT; TIM2 / TIM5 with UIFREMAP = 1: CNT[30:0], 16 bit timers: CNT[15:0] */
    uint32_t uif_copy; /* CNT[31] (UIFCPY) when UIFREMAP = 1, else 0 */
    uint32_t down;     /* CR1.DIR on TIM1 / 2 / 3 / 4 / 5 / 8, else 0 */
} TIM_CounterReading;

/* Channel enable mask (CCER bit positions): CCxE / CCxNE. */
#define TIM_CH1 0x0001U
#define TIM_CH1N 0x0004U
#define TIM_CH2 0x0010U
#define TIM_CH2N 0x0040U
#define TIM_CH3 0x0100U
#define TIM_CH3N 0x0400U
#define TIM_CH4 0x1000U

/* Flags (SR bit positions). */
#define TIM_FLAG_UPDATE 0x00000001U
#define TIM_FLAG_CC1 0x00000002U
#define TIM_FLAG_CC2 0x00000004U
#define TIM_FLAG_CC3 0x00000008U
#define TIM_FLAG_CC4 0x00000010U
#define TIM_FLAG_COM 0x00000020U
#define TIM_FLAG_TRIGGER 0x00000040U
#define TIM_FLAG_BREAK 0x00000080U
#define TIM_FLAG_BREAK2 0x00000100U
#define TIM_FLAG_CC1_OVERCAPTURE 0x00000200U
#define TIM_FLAG_CC2_OVERCAPTURE 0x00000400U
#define TIM_FLAG_CC3_OVERCAPTURE 0x00000800U
#define TIM_FLAG_CC4_OVERCAPTURE 0x00001000U
#define TIM_FLAG_SYSTEM_BREAK 0x00002000U
#define TIM_FLAG_CC5 0x00010000U
#define TIM_FLAG_CC6 0x00020000U
/* Interrupt enables (DIER bit positions 0..7). */
#define TIM_IT_UPDATE 0x01U
#define TIM_IT_CC1 0x02U
#define TIM_IT_CC2 0x04U
#define TIM_IT_CC3 0x08U
#define TIM_IT_CC4 0x10U
#define TIM_IT_COM 0x20U
#define TIM_IT_TRIGGER 0x40U
#define TIM_IT_BREAK 0x80U

/* TIM_EncoderInitTypeDef.mode (SMCR.SMS 001 / 010 / 011); filters 0..15; inverted 0 / 1. */
#define TIM_ENCODER_X2_TI1 1U
#define TIM_ENCODER_X2_TI2 2U
#define TIM_ENCODER_X4 3U
typedef struct
{
    uint32_t mode;
    uint32_t ti1_inverted;
    uint32_t ti2_inverted;
    uint32_t ti1_filter;
    uint32_t ti2_filter;
} TIM_EncoderInitTypeDef;

/* TIM_SlaveInitTypeDef.mode (SMCR.SMS codes; 1..3 only through TIM_EncoderInit) and .trigger (raw
 * SMCR.TS code). ETRF (7) is not offered. */
#define TIM_SLAVE_DISABLED 0U
#define TIM_SLAVE_RESET 4U
#define TIM_SLAVE_GATED 5U
#define TIM_SLAVE_TRIGGER 6U
#define TIM_SLAVE_EXT_CLOCK1 7U
#define TIM_SLAVE_RESET_TRIGGER 8U
#define TIM_TRIG_ITR0 0U
#define TIM_TRIG_ITR1 1U
#define TIM_TRIG_ITR2 2U
#define TIM_TRIG_ITR3 3U
#define TIM_TRIG_TI1F_ED 4U
#define TIM_TRIG_TI1FP1 5U
#define TIM_TRIG_TI2FP2 6U
#define TIM_TRIG_ITR4 8U
#define TIM_TRIG_ITR5 9U
#define TIM_TRIG_ITR6 10U
#define TIM_TRIG_ITR7 11U
#define TIM_TRIG_ITR8 12U
typedef struct
{
    uint32_t mode;
    uint32_t trigger;
    uint32_t master_slave;
} TIM_SlaveInitTypeDef;

/* DMA request enables (DIER bit positions 8..14). */
#define TIM_DMA_UPDATE 0x0100U
#define TIM_DMA_CC1 0x0200U
#define TIM_DMA_CC2 0x0400U
#define TIM_DMA_CC3 0x0800U
#define TIM_DMA_CC4 0x1000U
#define TIM_DMA_COM 0x2000U
#define TIM_DMA_TRIGGER 0x4000U

/* TIM-1. Writes PSC, ARR, RCR (RCR instances), CR1 (CEN = 0, UDIS = 0); no UG, no unit reset;
 * CR2, SMCR, DIER, CCMRx, CCER, CCRx, BDTR, AF1 / AF2, DCR, TISEL are kept. PARAM: instance, cfg,
 * every field range, the instance rules (counter mode, RCR, clock division), period 0 (the counter
 * would be blocked), TIM2 / TIM5 with uif_remap = 1 and period above 0x7FFFFFFF. STATE: bus clock
 * off; SMCR.MSM = 1 with SMS = 1000 and one_pulse = 1 (ES0392 2.16.1); BDTR instances with DTG or
 * LOCK set and a different clock_division (the dead time is counted in tDTS = CKD x tCK_INT; G).
 * BUSY: CEN = 1 with OPM = 1; STATE: CEN = 1 with OPM = 0 (R). Not checked: core clock, PSC / ARR
 * arithmetic, period against CCRx. Call TIM_GenerateUpdate to load PSC / ARR (ARPE = 1). */
/* Level: PARAM[F] STATE[F,r] BUSY[r] */
SPL_Status TIM_Init(TIM_TypeDef *tim, const TIM_InitTypeDef *cfg);
/* TIM-2. CR1 |= CEN inside a critical section (PRIMASK): a TIM_Disable from an ISR between the
 * read and the write cannot be undone. BUSY: OPM = 1 and CEN = 1 (the pulse is running; R); CEN = 1
 * with OPM = 0 is OK (idempotent). STATE: bus clock off. Gated / external clock / encoder modes
 * need CEN set before the first edge (RM 38.4.1). */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status TIM_Enable(TIM_TypeDef *tim);
/* TIM-3. CR1 &= ~CEN; a running period or pulse is cut on purpose (safe-stop path: not refused
 * for work in flight, METHOD 1.14 exception, approved 2026-11-18). Outputs stay at their last
 * level; MOE / CCxE are not changed (CCL-2 ZMN-08: for a defined output state call
 * TIM_DisableMainOutput on TIM1 / 8 / 15 / 16 / 17 or TIM_SetChannelsEnabled(..., 0) first; this call is
 * not the safe-output path). ISR-safe from a maskable ISR (single RMW). STATE: bus clock
 * off (at FAST the write is lost). */
/* Level: PARAM[F] STATE[F] */
SPL_Status TIM_Disable(TIM_TypeDef *tim);
/* TIM-4. EGR = UG (write-only register, direct store, never read). Caller: URS = 0 sets UIF;
 * the counter and the prescaler restart; RCR reloads at once; a running timer jumps in phase. */
/* Level: PARAM[F] STATE[F] */
SPL_Status TIM_GenerateUpdate(TIM_TypeDef *tim);
/* TIM-5. ARR = period. PARAM: period 0, above the counter width; with UIFREMAP = 1 on TIM2 / TIM5
 * above 0x7FFFFFFF. STATE: CEN = 1 with ARPE = 0 (ARR changes at once and the counter may be above
 * the new value; R). Caller: ARR and CCRx together need ARPE and OCxPE and one update. */
/* Level: PARAM[F] STATE[F,r] */
SPL_Status TIM_SetAutoReload(TIM_TypeDef *tim, uint32_t period);
/* TIM-6. PSC = prescaler (loaded at the next update). PARAM: prescaler above 0xFFFF. STATE: encoder
 * mode (SMS 1..3) with prescaler != 0 (RM 38.3.22). */
/* Level: PARAM[F] STATE[F] */
SPL_Status TIM_SetPrescaler(TIM_TypeDef *tim, uint32_t prescaler);
/* TIM-9. CCER |= mask (on = 1) or &= ~mask (on = 0); other channels are kept. mask is a non-empty
 * set of TIM_CH1..TIM_CH4 / TIM_CH1N..TIM_CH3N the instance has. PARAM: instance, empty mask or a
 * channel the instance does not have, on above 1. STATE: bus clock off; CR2.CCPC = 1 (CCxE writes
 * wait for COM). STATE (G, every level): on = 1 with a complementary channel while BDTR.DTG = 0
 * (upper and lower switch would conduct on the same edge). Not checked: pin alternate function,
 * MOE. The output is driven only with MOE = 1 on break timers. */
/* Level: PARAM[F] STATE[F,r] */
SPL_Status TIM_SetChannelsEnabled(TIM_TypeDef *tim, uint32_t mask, uint8_t on);
/* TIM-11. CCRx = compare (preload: effective at the next update when OCxPE = 1). PARAM: instance,
 * channel (1..4, the instance must have it), compare above the counter width (no check against
 * ARR, provisional U-2). STATE: bus clock off; the channel is in input mode (CCxS != 0, CCRx is
 * read only). Caller: ES0392 2.16.2, CCR > ARR keeps the output constant. */
/* Level: PARAM[F] STATE[F] */
SPL_Status TIM_SetCompare(TIM_TypeDef *tim, uint8_t ch, uint32_t compare);
/* TIM-23. One CR1 read, one CNT read; no side effect, ISR-safe. */
/* Level: PARAM[F] STATE[F] */
SPL_Status TIM_GetCounter(TIM_TypeDef *tim, TIM_CounterReading *rd);
/* TIM-25. CNT = count. PARAM: count above the counter width; TIM2 / TIM5 with UIFREMAP = 1 and bit
 * 31 set. Caller: races with the counting edge. */
/* Level: PARAM[F] STATE[F] */
SPL_Status TIM_SetCounter(TIM_TypeDef *tim, uint32_t count);
/* TIM-26. *flags = SR & instance mask; no side effect, ISR-safe. */
/* Level: PARAM[F] STATE[F] */
SPL_Status TIM_GetFlags(TIM_TypeDef *tim, uint32_t *flags);
/* TIM-27. SR = instance mask & ~flags (every flag is rc_w0: one store, never a read-modify-write),
 * then SR is read back (METHOD 1.7). PARAM: flags empty or outside the instance mask. Caller:
 * BIF / B2IF / SBIF are not cleared while the source is active; CCxIF is also cleared by reading
 * CCRx. ISR-safe. */
/* Level: PARAM[F] STATE[F] */
SPL_Status TIM_ClearFlags(TIM_TypeDef *tim, uint32_t flags);
/* TIM-28. DIER = (DIER & DMA bits) | mask: all interrupt bits become mask. PARAM: mask outside the
 * instance set. STATE (R, provisional U-11): a bit of mask that is not yet enabled while its flag
 * is set (a stale UIF would raise a spurious interrupt); nothing is written. Caller: NVIC vector
 * (shared vectors: TIM8 BRK / UP / TRG_COM with TIM12 / 13 / 14, TIM6 with DAC). */
/* Level: PARAM[F] STATE[F,r] */
SPL_Status TIM_InterruptConfig(TIM_TypeDef *tim, uint32_t mask);

/* ---- slice 2 ---- */

/* TIM_OCInitTypeDef.mode (CCMRx.OCxM[2:0]); 8..15 (re-triggerable, combined PWM) are not offered.
 */
#define TIM_OC_FROZEN 0U
#define TIM_OC_ACTIVE_ON_MATCH 1U
#define TIM_OC_INACTIVE_ON_MATCH 2U
#define TIM_OC_TOGGLE 3U
#define TIM_OC_FORCE_INACTIVE 4U
#define TIM_OC_FORCE_ACTIVE 5U /* hazard: drives the active level at once with CCxE and MOE set */
#define TIM_OC_PWM1 6U
#define TIM_OC_PWM2 7U

/* compare <= counter width (not checked against ARR); inverted = CCxP, inverted_n = CCxNP (only on
 * a channel with a complementary output); preload = OCxPE. */
typedef struct
{
    uint32_t mode;
    uint32_t compare;
    uint32_t inverted;
    uint32_t inverted_n;
    uint32_t preload;
} TIM_OCInitTypeDef;

/* TIM_ICInitTypeDef.selection (CCMRx.CCxS), polarity, prescaler 0..3 (1, 2, 4, 8 events), filter
 * 0..15 (ICxF). */
#define TIM_IC_SELECT_DIRECT 1U
#define TIM_IC_SELECT_INDIRECT 2U
#define TIM_IC_SELECT_TRC 3U
#define TIM_IC_RISING 0U
#define TIM_IC_FALLING 1U
/* TIM_IC_BOTH: both edges capture into the same CCR; the capture value does not say which edge produced it. The caller reads the
 * input level (the pin or the TIMx_SMCR / CCER polarity bookkeeping) in the handler, or uses two channels (CCL-2 YAP-09). */
#define TIM_IC_BOTH 2U
typedef struct
{
    uint32_t selection;
    uint32_t polarity;
    uint32_t prescaler;
    uint32_t filter;
} TIM_ICInitTypeDef;

/* TRGO source (CR2.MMS) 0..7 and TRGO2 source (CR2.MMS2, TIM1 / TIM8 only; codes with an OC5 / OC6
 * source are refused: 8, 9, 11..15). */
typedef struct
{
    uint32_t trgo;
    uint32_t trgo2;
} TIM_MasterTriggerTypeDef;

/* Break sources (AF1 / AF2 bit positions): enable and inversion. */
#define TIM_BRK_BKIN 0x0001U
#define TIM_BRK_COMP1 0x0002U
#define TIM_BRK_COMP2 0x0004U
#define TIM_BRK_BKIN_INVERTED 0x0200U
#define TIM_BRK_COMP1_INVERTED 0x0400U
#define TIM_BRK_COMP2_INVERTED 0x0800U
/* Idle output states (CR2.OISx bit positions). */
#define TIM_IDLE_OC1 0x0100U
#define TIM_IDLE_OC1N 0x0200U
#define TIM_IDLE_OC2 0x0400U
#define TIM_IDLE_OC2N 0x0800U
#define TIM_IDLE_OC3 0x1000U
#define TIM_IDLE_OC3N 0x2000U
#define TIM_IDLE_OC4 0x4000U
/* TIM_BreakDeadTimeInit: key that confirms a lock level above 0 (the lock cannot be undone until a
 * reset of the timer). */
#define TIM_BREAK_LOCK_KEY 0x544C4F43UL
/* TIM_EnableMainOutput re-reads MOE at most this many times (a count, not a time wait). */
#define TIM_MOE_READBACK_READS 4U

typedef struct
{
    uint32_t dead_time;  /* DTG 0..255 (TIM_CalcDeadTimeCode) */
    uint32_t lock_level; /* BDTR.LOCK 0..3 */
    uint32_t lock_key;   /* TIM_BREAK_LOCK_KEY when lock_level != 0, else 0 */
    uint32_t off_state_run;
    uint32_t off_state_idle;
    uint32_t auto_output_enable;
    uint32_t break_enable;
    uint32_t break_active_high;
    uint32_t break_filter;  /* 0..15 */
    uint32_t break2_enable; /* TIM1 / TIM8 only, else 0 */
    uint32_t break2_active_high;
    uint32_t break2_filter;
    uint32_t idle_states;    /* TIM_IDLE_* the instance has */
    uint32_t break_sources;  /* TIM_BRK_*, written complete (AF1 reset has BKINE = 1) */
    uint32_t break2_sources; /* TIM1 / TIM8 only (AF2) */
} TIM_BreakDeadTimeInitTypeDef;

typedef struct
{
    uint32_t moe;
    uint32_t lock_level;
} TIM_BreakStatus;

/* TIM-7. CCMRx channel half (CCxS = 00, OCxM, OCxPE, OCxFE = 0, OCxCE = 0), then CCER CCxP / CCxNP
 * (CCxE / CCxNE kept), then CCRx. PARAM: instance, channel the instance has, cfg, mode above 7,
 * compare above the counter width, inverted_n on a channel without a complementary output, flags
 * above 1. STATE: bus clock off; CCxE or CCxNE set; CR2.CCPC = 1; BDTR.LOCK >= 2 (CCxP / OCxM
 * frozen: a write would be ignored); CEN = 1 (R). Not checked: compare against ARR (one pulse mode
 * needs CNT < CCRx <= ARR), pin alternate function, MOE (break timers need MOE = 1 for any output),
 * ES0392 2.16.2. Call before TIM_BreakDeadTimeInit when a lock level above 1 is used. */
/* Level: PARAM[F] STATE[F,r] */
SPL_Status TIM_OutputCompareInit(TIM_TypeDef *tim, uint8_t ch, const TIM_OCInitTypeDef *cfg);
/* TIM-8. CCMRx channel half (CCxS, ICxPSC, ICxF, the output bits cleared), CCER CCxP / CCxNP.
 * PARAM: instance, channel, cfg, selection 1..3 (indirect needs the partner channel 1 / 2 or 3 / 4;
 * TRC needs a slave mode controller), polarity, prescaler, filter. STATE: bus clock off; CCxE = 1;
 * TRC while SMCR.TS is not an ITR input (generic ITR0..ITR8 set; the per-instance ITR table is
 * open, OPEN-T6); CEN = 1 (R). The encoder rule (no CCxNP = 1 on an encoder channel) is the
 * caller's. */
/* Level: PARAM[F] STATE[F,r] */
SPL_Status TIM_InputCaptureInit(TIM_TypeDef *tim, uint8_t ch, const TIM_ICInitTypeDef *cfg);
/* TIM-12. Destructive read: reading CCRx of an input channel clears CCxIF. PARAM: channel, value.
 * STATE: bus clock off; the channel is an output (CCxS = 00). ERR_HW: CCxOF set (CCRx is not read;
 * clear with TIM_ClearFlags(CCxOF), the data and CCxIF stay; R). WOULD_BLOCK: CCxIF clear (R).
 * Otherwise *value = CCRx. *value is unchanged on an error. Caller: two captures and a counter
 * wrap (count update events or keep the interval below ARR). */
/* Level: PARAM[F] STATE[F] HW[r] WOULD_BLOCK[r] */
SPL_Status TIM_ReadCapture(TIM_TypeDef *tim, uint8_t ch, uint32_t *value);
/* TIM-16. CR2 = (CR2 & ~(MMS | MMS2)) | image (the driver is the only writer of both fields).
 * PARAM: instance without a master mode selection (TIM13 / 14 / 16 / 17), trgo above the instance
 * limit (TIM1 / 2 / 3 / 4 / 5 / 8: 7, TIM12 / 15: 5, TIM6 / 7: 2), trgo2 on an instance other than
 * TIM1 / TIM8 or above 15 or a code with an OC5 / OC6 source. STATE: bus clock off; CEN = 1 (R). */
/* Level: PARAM[F] STATE[F,r] */
SPL_Status TIM_SetMasterTrigger(TIM_TypeDef *tim, const TIM_MasterTriggerTypeDef *cfg);
/* TIM-18. IRREVERSIBLE: the first BDTR write freezes LOCK until a reset of the timer; with
 * lock_level above 0 the dead time, break and idle configuration are frozen too (and CCxP / OSSR /
 * OSSI at level 2, OCxM / OCxPE at level 3). It must be the first write of BDTR
 * (TIM_EnableMainOutput and TIM_DisableMainOutput also write it). lock_level != 0 needs lock_key =
 * TIM_BREAK_LOCK_KEY at every level. Order: AF1 (RMW, ETRSEL kept; TIM1 / 8: AF2), CR2 OISx (RMW),
 * BDTR = full image in one store with MOE = 0, a dummy BDTR read, then BDTR (LOCK included, MOE
 * excluded) and the CR2 OISx fields are compared with the written image: a mismatch is
 * SPL_ERR_STATE (the registers were written; the protection asked for is not there). Check order:
 * PARAM (V), PARAM (G: break2 needs OSSR = OSSI = 1, an armed break needs a source, a locking call
 * needs every field in range), PARAM (K: key), STATE (V clock), STATE (G: LOCK already set, dead
 * time 0 with CCxNE set), STATE (R: MOE = 1). Recovery: reset the timer (RCC_AssertPeriphReset /
 * RCC_ReleasePeriphReset) and call again before any other BDTR write. Not checked: dead time
 * adequacy for the power stage, the BKIN pin alternate function and level, the COMPx inversion bit
 * against break_active_high (the caller keeps them consistent: RM AF1). Hazards by mode name:
 * off_state_idle = 0 (the pin is released in idle), auto_output_enable = 1 (MOE comes back by
 * itself after a break), lock_level = 3. */
/* Level: PARAM[F,r] STATE[F,r] */
SPL_Status TIM_BreakDeadTimeInit(TIM_TypeDef *tim, const TIM_BreakDeadTimeInitTypeDef *cfg);
/* TIM-19. BDTR |= MOE inside a critical section (a TIM_DisableMainOutput from an ISR cannot be
 * undone), then MOE is read back up to TIM_MOE_READBACK_READS times (the asynchronous set shows
 * late; a count, not a wait). STATE (G, every level): a complementary channel enabled while
 * BDTR.DTG = 0. ERR_HW (R): a break flag (BIF, B2IF, SBIF) set: nothing is written (MOE cannot be
 * set while the break input is active); or MOE still 0 after the re-reads (the write was made, the
 * outputs are not driven: break input active or system break locked). Not ISR-safe. */
/* Level: PARAM[F] STATE[F,r] HW[r] */
SPL_Status TIM_EnableMainOutput(TIM_TypeDef *tim);
/* TIM-20. BDTR &= ~MOE: the safe-stop path, never refused for work in flight (METHOD 1.14
 * exception) and no read back (MOE falls at once). After it the outputs follow RM Table 337 (OSSI =
 * 1: idle level, OSSI = 0: the timer releases the pins). ISR-safe from a maskable ISR. */
/* Level: PARAM[F] STATE[F] */
SPL_Status TIM_DisableMainOutput(TIM_TypeDef *tim);
/* TIM-21. *st = MOE and LOCK of BDTR (one read); no side effect. */
/* Level: PARAM[F] STATE[F] */
SPL_Status TIM_GetBreakStatus(TIM_TypeDef *tim, TIM_BreakStatus *st);
/* TIM-22. Pure arithmetic, no hardware: DTG for the dead time dead_time_ns at tDTS = dts_hz (the
 * timer kernel clock divided by the CKD ratio); ticks = ceil(ns x hz / 1e9) rounded up to the next
 * representable value (never less than asked). PARAM: dts_hz 0, dtg NULL, more than 1008 ticks. */
/* Level: PARAM[F] */
SPL_Status TIM_CalcDeadTimeCode(uint32_t dts_hz, uint32_t dead_time_ns, uint8_t *dtg);

/* TIM-13. TISEL field of the channel = sel (4 bits, 8 bits apart: TI1SEL [3:0], TI2SEL [11:8],
 * TI3SEL [19:16], TI4SEL [27:24]; the contract text says 4 bits apart, CMSIS and the RM field
 * positions win). Valid codes per instance and channel: TIM1 ch1 0 CH1 / 1 COMP1; TIM8 ch1 0 / 1
 * COMP2; TIM2 ch4 0..3 (CH4, COMP1, COMP2, COMP1 or COMP2); TIM3 ch1 0..3; TIM5 ch1 0..2 (CH1,
 * fdcan1_tmp, fdcan1_rtp); TIM12 ch1 0 / 1 (spdifrx_frame_sync); TIM15 ch1 0..6, ch2 0..3; TIM16
 * ch1 0..3 (CH1, LSI, LSE, WKUP_IT); TIM17 ch1 0, 2, 3 (CH1, HSE_1MHz, MCO1); every other
 * channel only 0. PARAM: instance without TISEL (TIM6 / 7), channel, sel not in the set. STATE:
 * bus clock off; CCxE = 1 (a source change may latch a false edge; strict choice, the RM does not
 * say). Caller: the selected source exists and runs (LSE, LSI, HSE, MCO, COMP, SPDIFRX, FDCAN). */
/* Level: PARAM[F] STATE[F] */
SPL_Status TIM_SetInputSelect(TIM_TypeDef *tim, uint8_t ch, uint32_t sel);
/* TIM-14. Encoder interface: CCMR1 (CC1S = CC2S = 01, ICxPSC 0, filters, OCxM[3] 0), CCER (CC1P,
 * CC2P = inverted flags, CC1NP = CC2NP = 0), then SMCR.SMS = mode (TS, MSM, ETx kept). Instances
 * TIM1 / 2 / 3 / 4 / 5 / 8. PARAM: instance, NULL, mode not 1..3, flags above 1, filter above 15.
 * STATE: bus clock off; CC1E or CC2E set; ECE = 1; PSC != 0; SMS != 0 (TIM_SlaveInit(DISABLED)
 * first); CEN = 1 (R). Caller: ARR first (the counter runs 0..ARR), CH1 / CH2 pins, then
 * TIM_SetChannelsEnabled and TIM_Enable; stale flags; the counter reset races the counting edge. */
/* Level: PARAM[F] STATE[F,r] */
SPL_Status TIM_EncoderInit(TIM_TypeDef *tim, const TIM_EncoderInitTypeDef *cfg);
/* TIM-15. Slave mode: SMCR = TS | MSM first (SMS 0), then SMS = mode in a second store; DISABLED
 * clears SMS in one store and TS / MSM in a second. ETx and ECE are kept. Instances TIM1 / 2 / 3 /
 * 4 / 5 / 8 / 12 / 15. PARAM: instance, NULL, mode not in {0, 4..8}, master_slave above 1, DISABLED
 * with a trigger or MSM, trigger not a connected TS code of the instance (ETRF is refused; the
 * ITR tables are in the contract), GATED with TI1F_ED. STATE: bus clock off; OPM = 1 with MSM = 1
 * and RESET_TRIGGER (ES0392 2.16.1); SMS != 0 and a new mode other than DISABLED (TS changes only
 * with SMS = 0); ECE = 1 with EXT_CLOCK1; CEN = 1 with a mode other than DISABLED (R: a trigger
 * mode may set CEN). Caller: the TI1 / TI2 channel setup, the master timer and its TRGO. */
/* Level: PARAM[F] STATE[F,r] */
SPL_Status TIM_SlaveInit(TIM_TypeDef *tim, const TIM_SlaveInitTypeDef *cfg);
/* TIM-29. DIER DMA request bits (8..14) = mask; the interrupt bits are kept. Valid bits per
 * instance (those with a DMAMUX request line): TIM1 / 8 0x7F00, TIM2 0x1F00, TIM3 / 5 0x5F00,
 * TIM4 0x0F00, TIM15 0x6300, TIM16 / 17 0x0300, TIM6 / 7 0x0100. PARAM: TIM12 / 13 / 14 (no DMA),
 * a bit outside the set. STATE: bus clock off; a request that turns on while its flag is set (R).
 * CCDS (CR2) is kept: the caller sets it for CCx requests on the update event. */
/* Level: PARAM[F] STATE[F,r] */
SPL_Status TIM_DmaRequestConfig(TIM_TypeDef *tim, uint32_t mask);
/* TIM-30. DCR = ((length - 1) << 8U) | base. Instances with a DCR: TIM1 / 2 / 3 / 4 / 5 / 8 / 15 /
 * 16 / 17. PARAM: other instance, base above 31, length not 1..18, a window past TISEL (word
 * offset 26) or over a reserved offset (the strict reading of the RM register maps, provisional).
 * STATE: bus clock off. DMAR is not touched. Caller: the DMA data size (TIM2 / 5 registers are 32
 * bit), the buffer cache maintenance, the DMAMUX request. */
/* Level: PARAM[F] STATE[F] */
SPL_Status TIM_DmaBurstConfig(TIM_TypeDef *tim, uint32_t base, uint32_t length);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_TIM_H */
