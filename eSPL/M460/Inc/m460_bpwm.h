#ifndef M460_BPWM_H
#define M460_BPWM_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* BPWM generator and capture driver, BPWM0 and BPWM1 (TRM M463/M467 Rev 1.03 section 6.11,
 * Docs/v0.1_BPWM_CONTRACT.md).
 *
 * Six channels per module share ONE 16-bit counter: alignment, prescaler and period belong to the
 * module, duty, inversion and output enable to the channel. A module is a generator or a capture
 * unit, not both.
 * Bring-up: kernel clock (CLK_KERNEL_BPWMn), module clock, BPWM_StructInit, BPWM_Init,
 * BPWM_SetInversion, BPWM_SetDuty, pins, BPWM_EnableOutputs, BPWM_StartCounter.
 * Time: one count = `prescale` clocks of the BPWM kernel clock. Edge-aligned: a period is `period`
 * counts, the output is high for the first `duty` counts. Center-aligned: a period is 2 * `period`
 * counts, the output is high for 2 * `duty` counts around the zero point. The
 * counter starts at the zero point: the first high time is half as long. Duty 0 is low all the
 * time, duty = period is high all the time. Not in v0.1: down counting, immediate and center
 * loading, capture with counter reload, clock from a timer. No complementary output, dead time or
 * brake in this unit: see EPWM.
 *
 * Check level: instance, NULL and module clock checks are FULL only; channels, masks, values and
 * the "only while stopped" rules are checked at every level. Interrupts: the driver does not touch
 * the NVIC; the caller enables the line of the module. A flag is set with its interrupt off too: a
 * handler looks only at the events it has enabled, and BPWM_ClearFlags comes before
 * BPWM_EnableInterrupts.
 *
 * Concurrency: one context per module for the writing functions, the registers hold all channels.
 * BPWM_SetDuty writes one register of its channel and may be called from an interrupt, but only
 * while no other context changes the period, prescaler or init of that channel: its check
 * "duty <= period" and its write are not one step. An interrupt between the check of
 * BPWM_SetPeriod and its write can leave a duty above the new period (external review M460-018).
 * Rule: BPWM_SetPeriod and BPWM_Init of a channel run in the context that calls
 * BPWM_SetDuty for it, or with that interrupt disabled. The driver takes no lock (R3). */

#define BPWM_CHANNEL_COUNT 6U
#define BPWM_PERIOD_MAX 65535U
#define BPWM_PRESCALE_MAX 4096U

/* Counter type. */
#define BPWM_ALIGN_EDGE 0U   /* counts up */
#define BPWM_ALIGN_CENTER 2U /* counts up, then down */

/* Counter events; compare events belong to channel n. In center alignment PERIOD is the middle of
 * the low time. */
#define BPWM_EVENT_ZERO (1UL << 0)
#define BPWM_EVENT_PERIOD (1UL << 8)
#define BPWM_EVENT_COMPARE_UP(n) (1UL << (16U + (n)))
#define BPWM_EVENT_COMPARE_DOWN(n) (1UL << (24U + (n)))
#define BPWM_EVENTS_ALL 0x3F3F0101UL

/* EADC trigger events. */
#define BPWM_ADC_TRIGGER_OFF 0U
#define BPWM_ADC_TRIGGER_ZERO 1U
#define BPWM_ADC_TRIGGER_PERIOD 2U
#define BPWM_ADC_TRIGGER_ZERO_PERIOD 3U
#define BPWM_ADC_TRIGGER_COMPARE_UP 4U   /* of the own channel */
#define BPWM_ADC_TRIGGER_COMPARE_DOWN 5U /* of the own channel */

/* Module whose trigger starts the counter. */
#define BPWM_SYNC_OFF 0U
#define BPWM_SYNC_FROM_EPWM0 1U
#define BPWM_SYNC_FROM_EPWM1 2U
#define BPWM_SYNC_FROM_BPWM0 3U
#define BPWM_SYNC_FROM_BPWM1 4U

/* Capture flags of channel n. */
#define BPWM_CAPTURE_RISING(n) (1UL << (n))
#define BPWM_CAPTURE_FALLING(n) (1UL << (8U + (n)))
#define BPWM_CAPTURE_ALL 0x00003F3FUL

typedef struct
{
    uint32_t align;    /* BPWM_ALIGN_* */
    uint32_t prescale; /* 1..4096 kernel clocks per count */
    uint32_t period;   /* 2..65535 counts */
} BPWM_InitTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* Fills cfg: edge-aligned, prescaler 1, period 1000.
 * PARAM: cfg is NULL.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status BPWM_StructInit(BPWM_InitTypeDef *cfg);

/* Configures a stopped module as PWM generator: all duties 0; interrupts, EADC triggers,
 * synchronous start and capture off, flags cleared, counter 0. Output enables, inversion (none
 * after a reset of the module) and forced levels are not changed: an enabled pin does not jump.
 * PARAM: bpwm is not BPWM0 or BPWM1, cfg is NULL (FULL); a value is not allowed.
 * STATE: the module clock is off (FULL); the counter is running.
 * HW: mode, prescaler, period or waveform does not read back; the module is not configured and
 * every output is released (POEN = 0, as EPWM_ChannelInit). The registers written with 0 (duties,
 * interrupts, capture, triggers, synchronous start) are not compared.
 * State on failure: PARAM and STATE write nothing.
 * Caller: the counter clock source is the kernel clock (BPWM_CLKSRC as after reset). */
/* Level: PARAM[F,r] STATE[r] HW[r] */
SPL_Status BPWM_Init(BPWM_T *bpwm, const BPWM_InitTypeDef *cfg);

/* Channels of the mask show the opposite level, also of a forced level; the others do not: the mask
 * is the whole list.
 * PARAM: bpwm is not BPWM0 or BPWM1 (FULL); channels has bits above channel 5.
 * STATE: the module clock is off (FULL); the counter is running, or the module is not configured.
 * Caller: none */
/* Level: PARAM[r] STATE[r] */
SPL_Status BPWM_SetInversion(BPWM_T *bpwm, uint32_t channels);

/* New duty in counts, taken over by the chip at the end of the present period.
 * PARAM: bpwm is not BPWM0 or BPWM1 (FULL); channel above 5, duty above the configured period.
 * STATE: the module clock is off (FULL); no BPWM_Init, or a capture module.
 * Caller: none */
/* Level: PARAM[r] STATE[r] */
SPL_Status BPWM_SetDuty(BPWM_T *bpwm, uint32_t channel, uint32_t duty);

/* New period of all channels, taken over at the end of the present period; the duties stay.
 * PARAM: bpwm is not BPWM0 or BPWM1 (FULL); period outside 2..65535 or below the duty of a channel.
 * STATE: the module clock is off (FULL); no BPWM_Init, or a capture module.
 * Caller: a shorter period: lower the duties first, they are taken over at a period end too. Called
 * right after BPWM_EVENT_ZERO, duties and period fall into the same period end. */
/* Level: PARAM[r] STATE[r] */
SPL_Status BPWM_SetPeriod(BPWM_T *bpwm, uint32_t period);

/* Connects the generators of the channels in the mask (bit n = channel n) to their pins.
 * PARAM: bpwm is not BPWM0 or BPWM1 (FULL); channels is empty or has bits above channel 5.
 * STATE: the module clock is off (FULL); the module is not configured.
 * Caller: none */
/* Level: PARAM[r] STATE[r] */
SPL_Status BPWM_EnableOutputs(BPWM_T *bpwm, uint32_t channels);

/* Makes the pins of the channels tri-state.
 * PARAM: bpwm is not BPWM0 or BPWM1 (FULL); channels is empty or has bits above channel 5.
 * STATE: the module clock is off.
 * Caller: a resistor holds the level of the power stage. */
/* Level: PARAM[r] */
SPL_Status BPWM_DisableOutputs(BPWM_T *bpwm, uint32_t channels);

/* Forces the pins of the channels to the levels of the mask `levels`; the counters go on. The
 * inversion of the channel applies after it.
 * PARAM: bpwm is not BPWM0 or BPWM1 (FULL); channels is empty or has bits above channel 5, levels
 * has bits outside channels.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[r] */
SPL_Status BPWM_ForceLevels(BPWM_T *bpwm, uint32_t channels, uint32_t levels);

/* Gives the pins back to the generators.
 * PARAM: bpwm is not BPWM0 or BPWM1 (FULL); channels is empty or has bits above channel 5.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[r] */
SPL_Status BPWM_ReleaseLevels(BPWM_T *bpwm, uint32_t channels);

/* Starts the counter of the module.
 * PARAM: bpwm is not BPWM0 or BPWM1.
 * STATE: the module clock is off (FULL); BPWM_Init or BPWM_CaptureInit was never called or failed.
 * Caller: the pins are ready: the first period begins at once. */
/* Level: STATE[r] */
SPL_Status BPWM_StartCounter(BPWM_T *bpwm);

/* Stops the counter at once. The outputs KEEP their present level, high included.
 * PARAM: bpwm is not BPWM0 or BPWM1.
 * STATE: the module clock is off.
 * Caller: for a safe level call BPWM_ForceLevels or BPWM_DisableOutputs first. */
/* Level: - */
SPL_Status BPWM_StopCounter(BPWM_T *bpwm);

/* Prepares the counter for a start by the trigger of another or the own module (BPWM_SYNC_*).
 * PARAM: bpwm is not BPWM0 or BPWM1 (FULL); source unknown.
 * STATE: the module clock is off (FULL); the module is not configured (not for OFF).
 * Caller: the module clock of the source is on too. */
/* Level: PARAM[r] STATE[r] */
SPL_Status BPWM_ConfigSyncStart(BPWM_T *bpwm, uint32_t source);

/* Starts every prepared channel of EPWM0, EPWM1, BPWM0 and BPWM1 that has this module as source.
 * PARAM: bpwm is not BPWM0 or BPWM1.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: - */
SPL_Status BPWM_TriggerSyncStart(BPWM_T *bpwm);

/* Event that starts EADC conversions, as trigger of the channel (EADC_TRIGGER_BPWM0, _BPWM1 join
 * the triggers of all channels).
 * PARAM: bpwm is not BPWM0 or BPWM1 (FULL); channel above 5, trigger unknown.
 * STATE: the module clock is off (FULL); the module is not configured (not for OFF).
 * Caller: COMPARE_DOWN exists in center alignment only. */
/* Level: PARAM[r] STATE[r] */
SPL_Status BPWM_SetAdcTrigger(BPWM_T *bpwm, uint32_t channel, uint32_t trigger);

/* Counter events (BPWM_EVENT_*) that raise the interrupt of the module; others are not
 * changed.
 * PARAM: bpwm is not BPWM0 or BPWM1 (FULL); events is empty or has unknown bits.
 * STATE: the module clock is off (FULL); the module is not configured.
 * Caller: handlers BPWM0_IRQHandler, BPWM1_IRQHandler; BPWM_ClearFlags
 * first, an old flag raises the interrupt at once. COMPARE_DOWN comes in center alignment only;
 * edge-aligned, duty = period - 1 and more give no COMPARE_UP. */
/* Level: PARAM[r] STATE[r] */
SPL_Status BPWM_EnableInterrupts(BPWM_T *bpwm, uint32_t events);

/* Counterpart of BPWM_EnableInterrupts.
 * PARAM: bpwm is not BPWM0 or BPWM1 (FULL); events is empty or has unknown bits.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[r] */
SPL_Status BPWM_DisableInterrupts(BPWM_T *bpwm, uint32_t events);

/* *events = BPWM_EVENT_* that happened since they were cleared. No side effect.
 * PARAM: bpwm is not BPWM0 or BPWM1, events is NULL.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status BPWM_ReadFlags(BPWM_T *bpwm, uint32_t *events);

/* Clears events; others are not touched.
 * PARAM: bpwm is not BPWM0 or BPWM1 (FULL); events is empty or has unknown bits.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[r] */
SPL_Status BPWM_ClearFlags(BPWM_T *bpwm, uint32_t events);

/* Configures a stopped module as capture unit for the channels of the mask: the counter runs freely
 * 0..65535, one count per `prescale` kernel clocks, and is latched at both edges of each pin. Pulse
 * width = falling - rising, period = rising - last rising, both modulo 65536.
 * PARAM: bpwm is not BPWM0 or BPWM1 (FULL); channels is empty or has bits above channel 5, prescale
 * outside 1..4096.
 * STATE: the module clock is off (FULL); the counter is running.
 * HW: a register does not read back; the module is not configured.
 * State on failure: PARAM and STATE write nothing.
 * Caller: the outputs of the channels are disabled; times up to 65535 counts, longer ones cannot be
 * told apart. */
/* Level: PARAM[r] STATE[r] HW[r] */
SPL_Status BPWM_CaptureInit(BPWM_T *bpwm, uint32_t channels, uint32_t prescale);

/* Counter values at the last rising and the last falling edge.
 * PARAM: bpwm is not BPWM0 or BPWM1, rising or falling is NULL (FULL); channel above 5.
 * STATE: the module clock is off.
 * Caller: valid after the flag of the edge; read before the next edge of the same kind. */
/* Level: PARAM[F,r] */
SPL_Status BPWM_ReadCapture(BPWM_T *bpwm, uint32_t channel, uint32_t *rising, uint32_t *falling);

/* Capture flags (BPWM_CAPTURE_*) that raise the interrupt of the module; the mask is the whole
 * list.
 * PARAM: bpwm is not BPWM0 or BPWM1 (FULL); captures has unknown bits.
 * STATE: the module clock is off (FULL); a channel that BPWM_CaptureInit did not get.
 * Caller: same handlers as BPWM_EnableInterrupts; BPWM_ClearCaptureFlags first. */
/* Level: PARAM[r] STATE[r] */
SPL_Status BPWM_SetCaptureInterrupts(BPWM_T *bpwm, uint32_t captures);

/* *captures = edges seen (BPWM_CAPTURE_*), *lost = edges whose latch was overwritten before its
 * flag was cleared. No side effect.
 * PARAM: bpwm is not BPWM0 or BPWM1, captures or lost is NULL.
 * STATE: the module clock is off.
 * Caller: a lost bit disappears with its flag (BPWM_ClearCaptureFlags). */
/* Level: PARAM[F] */
SPL_Status BPWM_ReadCaptureFlags(BPWM_T *bpwm, uint32_t *captures, uint32_t *lost);

/* Clears capture flags; others are not touched.
 * PARAM: bpwm is not BPWM0 or BPWM1 (FULL); captures is empty or has unknown bits.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[r] */
SPL_Status BPWM_ClearCaptureFlags(BPWM_T *bpwm, uint32_t captures);

#ifdef __cplusplus
}
#endif

#endif /* M460_BPWM_H */
