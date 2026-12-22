#ifndef M460_EPWM_H
#define M460_EPWM_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* EPWM generator and capture driver, EPWM0 and EPWM1 (TRM M463/M467 Rev 1.03 section 6.12,
 * Docs/v0.1_EPWM_CONTRACT.md).
 *
 * Six channels per module, each with its own 16-bit counter. Channels 0/1, 2/3 and 4/5 form the
 * pairs 0, 1, 2 for complementary output and brake.
 * Bring-up: kernel clock (CLK_KERNEL_EPWMn), module clock, EPWM_StructInit, EPWM_ChannelInit,
 * EPWM_SetComplementary and EPWM_ConfigBrake if needed, pins, EPWM_EnableOutputs,
 * EPWM_StartChannels.
 * Time: one count = (prescale) clocks of the EPWM kernel clock. Edge-aligned: a period is `period`
 * counts, the output is high for the first `duty` counts. Center-aligned: a period is 2 * `period`
 * counts, the output is high for 2 * `duty` counts around the zero point. The
 * counter starts at the zero point: the first high time is half as long. Duty 0 is low all the
 * time, duty = period is high all the time. Not in v0.1: down counting, one-shot, window and group
 * loading, free trigger comparator, phase shift, DAC trigger, interrupt accumulator, fault
 * detection, leading edge blanking, external events, capture by PDMA, clock from a timer.
 *
 * Check level: instance, NULL, module clock and lock checks are FULL only; channels, masks, values
 * and the "only while stopped" rules are checked at every level.
 * Interrupts: the driver does not touch the NVIC; the caller enables the line of the pair. A flag
 * is set with its interrupt off too: a handler looks only at the events it has enabled, and
 * EPWM_ClearFlags comes before EPWM_EnableInterrupts.
 * In a complementary pair the chip uses counter, period and prescaler of the even channel only;
 * functions that act on them return STATE for the odd channel. Both pins use the inversion of the
 * even channel.
 * A channel without a good EPWM_ChannelInit or EPWM_CaptureInit: start, synchronous start, duty,
 * period, output enable, interrupts and EADC trigger answer STATE at every level. Stop, output
 * disable, forced levels, brake, reads and clears work, and so does EPWM_SetComplementary: the pair
 * still needs EPWM_ChannelInit of the even channel before it starts. A forced level reaches the pin
 * only while its output is enabled: after SPL_ERR_HW of EPWM_ChannelInit the pin is tri-state.
 *
 * Concurrency: one context per module for the writing functions, the registers hold all channels.
 * EPWM_SetDuty writes one register of its channel and may be called from an interrupt, but only
 * while no other context changes the period, prescaler or init of that channel: its check
 * "duty <= period" and its write are not one step. An interrupt between the check of
 * EPWM_SetPeriod and its write can leave a duty above the new period (external review M460-018).
 * Rule: EPWM_SetPeriod and EPWM_ChannelInit of a channel run in the context that calls
 * EPWM_SetDuty for it, or with that interrupt disabled. The driver takes no lock (R3). */

#define EPWM_CHANNEL_COUNT 6U
#define EPWM_PAIR_COUNT 3U
#define EPWM_PERIOD_MAX 65535U
#define EPWM_PRESCALE_MAX 4096U
#define EPWM_DEADTIME_MAX 4096U

/* Counter type. */
#define EPWM_ALIGN_EDGE 0U   /* counts up */
#define EPWM_ALIGN_CENTER 2U /* counts up, then down */

/* Output of a braked channel, before the inversion: LOW at an inverted channel is a high pin. */
#define EPWM_BRAKE_IGNORE 0U
#define EPWM_BRAKE_TRISTATE 1U
#define EPWM_BRAKE_LOW 2U
#define EPWM_BRAKE_HIGH 3U

/* Brake sources. LATCHED sources (edge) hold the brake until EPWM_ReleaseBrake; FOLLOW sources
 * (level) release it by themselves at the first period start after the cause has gone. */
#define EPWM_BRAKE_ACMP0_LATCHED (1UL << 0)
#define EPWM_BRAKE_ACMP1_LATCHED (1UL << 1)
#define EPWM_BRAKE_ACMP2_LATCHED (1UL << 2)
#define EPWM_BRAKE_ACMP3_LATCHED (1UL << 3)
#define EPWM_BRAKE_PIN0_LATCHED (1UL << 4)
#define EPWM_BRAKE_PIN1_LATCHED (1UL << 5)
#define EPWM_BRAKE_ACMP0_FOLLOW (1UL << 8)
#define EPWM_BRAKE_ACMP1_FOLLOW (1UL << 9)
#define EPWM_BRAKE_ACMP2_FOLLOW (1UL << 10)
#define EPWM_BRAKE_ACMP3_FOLLOW (1UL << 11)
#define EPWM_BRAKE_PIN0_FOLLOW (1UL << 12)
#define EPWM_BRAKE_PIN1_FOLLOW (1UL << 13)
#define EPWM_BRAKE_SOURCES_ALL 0x00003F3FUL

/* Brake flags of EPWM_ReadBrakeFlags, per channel n: cause seen, output braked now. */
#define EPWM_BRAKE_FLAG_LATCHED(n) (1UL << (n))
#define EPWM_BRAKE_FLAG_FOLLOW(n) (1UL << (8U + (n)))
#define EPWM_BRAKE_ACTIVE_LATCHED(n) (1UL << (16U + (n)))
#define EPWM_BRAKE_ACTIVE_FOLLOW(n) (1UL << (24U + (n)))

/* Counter events of channel n. In center alignment PERIOD is the middle of the low time. */
#define EPWM_EVENT_ZERO(n) (1UL << (n))
#define EPWM_EVENT_PERIOD(n) (1UL << (8U + (n)))
#define EPWM_EVENT_COMPARE_UP(n) (1UL << (16U + (n)))
#define EPWM_EVENT_COMPARE_DOWN(n) (1UL << (24U + (n)))
#define EPWM_EVENTS_ALL 0x3F3F3F3FUL

/* EADC trigger events (EPWM_EADCTS TRGSEL of the own channel). */
#define EPWM_ADC_TRIGGER_OFF 0U
#define EPWM_ADC_TRIGGER_ZERO 1U
#define EPWM_ADC_TRIGGER_PERIOD 2U
#define EPWM_ADC_TRIGGER_ZERO_PERIOD 3U
#define EPWM_ADC_TRIGGER_COMPARE_UP 4U
#define EPWM_ADC_TRIGGER_COMPARE_DOWN 5U

/* Module whose EPWM_TriggerSyncStart starts the channels. */
#define EPWM_SYNC_FROM_EPWM0 0U
#define EPWM_SYNC_FROM_EPWM1 1U
#define EPWM_SYNC_FROM_BPWM0 2U
#define EPWM_SYNC_FROM_BPWM1 3U

/* Capture flags of channel n. */
#define EPWM_CAPTURE_RISING(n) (1UL << (n))
#define EPWM_CAPTURE_FALLING(n) (1UL << (8U + (n)))
#define EPWM_CAPTURE_ALL 0x00003F3FUL

typedef struct
{
    uint32_t align;    /* EPWM_ALIGN_* */
    uint32_t prescale; /* 1..4096 kernel clocks per count */
    uint32_t period;   /* 2..65535 counts */
    uint32_t duty;     /* 0..period counts */
    uint32_t inverted; /* 1: the pin shows the opposite level, also of forced and braked levels;
                          in a complementary pair both pins */
} EPWM_ChannelTypeDef;

typedef struct
{
    uint32_t sources;    /* EPWM_BRAKE_*_LATCHED, *_FOLLOW; 0: software brake only */
    uint32_t evenAction; /* EPWM_BRAKE_IGNORE, TRISTATE, LOW, HIGH */
    uint32_t oddAction;
    uint32_t interrupt; /* 1: both brake flags raise the BRAKEn interrupt */
} EPWM_BrakeTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* Fills cfg: edge-aligned, prescaler 1, period 1000, duty 0, not inverted.
 * PARAM: cfg is NULL.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status EPWM_StructInit(EPWM_ChannelTypeDef *cfg);

/* Configures one stopped channel as PWM generator. Its interrupts, EADC trigger, synchronous start
 * and capture are switched off, its flags cleared, its counter set to 0. The output enable, forced
 * level, pair and brake settings are not changed.
 * PARAM: epwm is not EPWM0 or EPWM1, cfg is NULL (FULL); a value is not allowed.
 * STATE: the module clock is off (FULL); the channel is running.
 * STATE also: odd channel of a complementary pair.
 * HW: a register does not read back; the channel is not configured, its pin is tri-state (in a
 * complementary pair both): EPWM_EnableOutputs after the next good configuration.
 * State on failure: PARAM and STATE write nothing.
 * Caller: a resistor holds the level of the power stage while a pin is tri-state. The pair of the
 * channel counts the kernel clock (EPWM_CLKSRC as after reset). */
/* Level: PARAM[F,r] STATE[r] HW[r] */
SPL_Status EPWM_ChannelInit(EPWM_T *epwm, uint32_t channel, const EPWM_ChannelTypeDef *cfg);

/* Makes a stopped pair complementary: the odd pin shows the opposite of the even pin, both from
 * the settings of the even channel, its inversion included. deadTime: kernel clocks (not counts)
 * both switches stay off at every change (pins low, high when inverted), 0 = none, at most 4096.
 * The settings of the odd channel are erased, its events and triggers are switched off. enable = 0
 * makes the pair independent again; the pin of an odd channel that was part of the pair becomes
 * tri-state and needs EPWM_ChannelInit, then EPWM_EnableOutputs. The even pin is not changed.
 * PARAM: epwm is not EPWM0 or EPWM1 (FULL); pair above 2, enable above 1, deadTime too long.
 * STATE: the module clock is off, the register lock is closed (FULL); a channel of the pair runs;
 * enable is 1 and only one pin of the pair is forced (EPWM_ForceLevels): force both or none first.
 * HW: a register does not read back (register lock): the pair is independent, neither channel is
 * configured and both pins are tri-state, also when it was complementary before: EPWM_EnableOutputs
 * after the next good configuration. Forced levels (EPWM_ForceLevels) do not reach the pins then.
 * State on failure: PARAM and STATE write nothing.
 * Caller: a resistor holds the level of the power stage while a pin is tri-state; register lock
 * open; dead time longer than the switching time of the power stage, shorter than the shortest
 * pulse. */
/* Level: PARAM[r] STATE[F,r] HW[r] */
SPL_Status EPWM_SetComplementary(EPWM_T *epwm, uint32_t pair, uint32_t enable, uint32_t deadTime);

/* New duty in counts, taken over by the chip at the end of the present period.
 * PARAM: epwm is not EPWM0 or EPWM1 (FULL); channel above 5, duty above the configured period.
 * STATE: the module clock is off (FULL); odd channel of a complementary pair, no EPWM_ChannelInit,
 * a capture channel.
 * Caller: none */
/* Level: PARAM[r] STATE[r] */
SPL_Status EPWM_SetDuty(EPWM_T *epwm, uint32_t channel, uint32_t duty);

/* New period and duty, taken over at the end of the present period.
 * PARAM: epwm is not EPWM0 or EPWM1 (FULL); channel above 5, period outside 2..65535, duty above
 * period.
 * STATE: the module clock is off (FULL); odd channel of a complementary pair, no EPWM_ChannelInit,
 * a capture channel.
 * Caller: two registers: a period end between the two writes shows one more period of the longer
 * length: the old one with the new duty, or the new one with the old duty. Called right after
 * EPWM_EVENT_ZERO both fall into the same period end. */
/* Level: PARAM[r] STATE[r] */
SPL_Status EPWM_SetPeriod(EPWM_T *epwm, uint32_t channel, uint32_t period, uint32_t duty);

/* Connects the generators of the channels in the mask (bit n = channel n) to their pins.
 * PARAM: epwm is not EPWM0 or EPWM1 (FULL); channels is empty or has bits above channel 5.
 * STATE: the module clock is off (FULL); a channel is not configured: no output is enabled.
 * Caller: none */
/* Level: PARAM[r] STATE[r] */
SPL_Status EPWM_EnableOutputs(EPWM_T *epwm, uint32_t channels);

/* Makes the pins of the channels tri-state.
 * PARAM: epwm is not EPWM0 or EPWM1 (FULL); channels is empty or has bits above channel 5.
 * STATE: the module clock is off.
 * Caller: a resistor holds the level of the power stage. */
/* Level: PARAM[r] */
SPL_Status EPWM_DisableOutputs(EPWM_T *epwm, uint32_t channels);

/* Forces the pins of the channels to the levels of the mask `levels`; the counters go on. The
 * inversion of the channel applies after it.
 * PARAM: epwm is not EPWM0 or EPWM1 (FULL); channels is empty or has bits above channel 5, levels
 * has bits outside channels.
 * STATE: the module clock is off.
 * Caller: in a complementary pair force both channels: there is no dead time between them. The
 * output must be enabled: the pin of a disabled one stays tri-state, with SPL_OK. */
/* Level: PARAM[r] */
SPL_Status EPWM_ForceLevels(EPWM_T *epwm, uint32_t channels, uint32_t levels);

/* Gives the pins back to the generators.
 * PARAM: epwm is not EPWM0 or EPWM1 (FULL); channels is empty or has bits above channel 5.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[r] */
SPL_Status EPWM_ReleaseLevels(EPWM_T *epwm, uint32_t channels);

/* Starts the counters of the channels, all in the same clock.
 * PARAM: epwm is not EPWM0 or EPWM1 (FULL); channels is empty or has bits above channel 5.
 * STATE: the module clock is off (FULL); a channel is not configured, or the mask has only odd
 * channels of complementary pairs: no channel is started.
 * Caller: start a complementary pair with its even channel; the bit of the odd one is ignored. */
/* Level: PARAM[r] STATE[r] */
SPL_Status EPWM_StartChannels(EPWM_T *epwm, uint32_t channels);

/* Stops the counters at once. A generator output KEEPS its present level, high included.
 * PARAM: epwm is not EPWM0 or EPWM1 (FULL); channels is empty or has bits above channel 5.
 * STATE: the module clock is off; channels has only odd channels of complementary pairs (their pair
 * counts on the even channel; in a mixed mask the odd bit is ignored, as in EPWM_StartChannels).
 * Caller: for a safe level call EPWM_ForceLevels or EPWM_DisableOutputs first. */
/* Level: PARAM[r] STATE[r] */
SPL_Status EPWM_StopChannels(EPWM_T *epwm, uint32_t channels);

/* Prepares the channels for a start by the trigger of another or the own module; the bits of other
 * channels are taken out, so the mask is the whole list.
 * PARAM: epwm is not EPWM0 or EPWM1 (FULL); channels has bits above channel 5, source above 3.
 * STATE: the module clock is off (FULL); a channel is not configured, or the mask has only odd
 * channels of complementary pairs. An empty mask is allowed: no channel waits any more.
 * Caller: the module clock of the source is on too. The bit of an odd channel of a complementary
 * pair is ignored. */
/* Level: PARAM[r] STATE[r] */
SPL_Status EPWM_ConfigSyncStart(EPWM_T *epwm, uint32_t channels, uint32_t source);

/* Starts every prepared channel of EPWM0, EPWM1, BPWM0 and BPWM1 that has this module as source.
 * PARAM: epwm is not EPWM0 or EPWM1.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: - */
SPL_Status EPWM_TriggerSyncStart(EPWM_T *epwm);

/* Brake of one pair. Flags of an old brake are kept: with interrupt = 1 they raise the interrupt at
 * once, EPWM_ReleaseBrake clears them. The software brake works with sources = 0.
 * PARAM: epwm is not EPWM0 or EPWM1, cfg is NULL (FULL); pair above 2, a value is not allowed.
 * STATE: the module clock is off, the register lock is closed.
 * HW: a register does not read back (register lock): the pair has NO protection.
 * State on failure: PARAM and STATE write nothing.
 * Caller: register lock open; the sources are configured first (EPWM_ConfigBrakePin, ACMP). */
/* Level: PARAM[F,r] STATE[F] HW[r] */
SPL_Status EPWM_ConfigBrake(EPWM_T *epwm, uint32_t pair, const EPWM_BrakeTypeDef *cfg);

/* Input of brake pin 0 or 1: activeLow 1 brakes at low level or falling edge, 0 at high level or
 * rising edge; filter 0 = off, else 1..8 equal samples, one sample per HCLK / 2^divider (0..7).
 * PARAM: epwm is not EPWM0 or EPWM1 (FULL); a value is not allowed.
 * STATE: the module clock is off.
 * Caller: before EPWM_ConfigBrake, or the change itself can brake. */
/* Level: PARAM[r] */
SPL_Status EPWM_ConfigBrakePin(EPWM_T *epwm, uint32_t pin, uint32_t activeLow, uint32_t filter,
                               uint32_t divider);

/* Brakes the pair by software; latched, like a latched source.
 * PARAM: epwm is not EPWM0 or EPWM1 (FULL); pair above 2.
 * STATE: the module clock is off, the register lock is closed (FULL).
 * HW: the latched flag of the pair is not set (register lock).
 * Caller: register lock open; EPWM_ConfigBrake gave the action. */
/* Level: PARAM[r] STATE[F] HW[r] */
SPL_Status EPWM_TriggerBrake(EPWM_T *epwm, uint32_t pair);

/* Clears the brake flags of the pair; the outputs return at the next period start when no source is
 * active any more.
 * PARAM: epwm is not EPWM0 or EPWM1 (FULL); pair above 2.
 * STATE: the module clock is off, the register lock is closed (FULL).
 * HW: a flag is still set: register lock, or a FOLLOW source is still active.
 * Caller: register lock open; the cause was examined. Never call this from a timer or a loop that
 * hides the fault. */
/* Level: PARAM[r] STATE[F] HW[r] */
SPL_Status EPWM_ReleaseBrake(EPWM_T *epwm, uint32_t pair);

/* *flags = EPWM_BRAKE_FLAG_* and EPWM_BRAKE_ACTIVE_* bits of all channels. No side effect.
 * PARAM: epwm is not EPWM0 or EPWM1, flags is NULL.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status EPWM_ReadBrakeFlags(EPWM_T *epwm, uint32_t *flags);

/* Event of the channel that starts EADC conversions (EPWM_ADC_TRIGGER_*).
 * PARAM: epwm is not EPWM0 or EPWM1 (FULL); channel above 5, trigger unknown.
 * STATE: the module clock is off (FULL); odd channel of a complementary pair, or a channel that is
 * not configured (not for OFF).
 * Caller: COMPARE_DOWN exists in center alignment only. */
/* Level: PARAM[r] STATE[r] */
SPL_Status EPWM_SetAdcTrigger(EPWM_T *epwm, uint32_t channel, uint32_t trigger);

/* Counter events (EPWM_EVENT_*) that raise the interrupt of their pair; others are not changed.
 * PARAM: epwm is not EPWM0 or EPWM1 (FULL); events is empty or has unknown bits.
 * STATE: the module clock is off (FULL); an event of the odd channel of a complementary pair, or of
 * a channel that is not configured.
 * Caller: handlers EPWM0P0..P2_IRQHandler, EPWM1P0..P2_IRQHandler, one per pair; EPWM_ClearFlags
 * first, an old flag raises the interrupt at once. COMPARE_DOWN comes in center alignment only. */
/* Level: PARAM[r] STATE[r] */
SPL_Status EPWM_EnableInterrupts(EPWM_T *epwm, uint32_t events);

/* Counterpart of EPWM_EnableInterrupts.
 * PARAM: epwm is not EPWM0 or EPWM1 (FULL); events is empty or has unknown bits.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[r] */
SPL_Status EPWM_DisableInterrupts(EPWM_T *epwm, uint32_t events);

/* *events = EPWM_EVENT_* that happened since they were cleared. No side effect.
 * PARAM: epwm is not EPWM0 or EPWM1, events is NULL.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status EPWM_ReadFlags(EPWM_T *epwm, uint32_t *events);

/* Clears events; others are not touched.
 * PARAM: epwm is not EPWM0 or EPWM1 (FULL); events is empty or has unknown bits.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[r] */
SPL_Status EPWM_ClearFlags(EPWM_T *epwm, uint32_t events);

/* Configures one stopped channel as capture input: the counter runs freely 0..65535, one count
 * per `prescale` kernel clocks, and is latched at both edges of the pin. Pulse width = falling -
 * rising, period = rising - last rising, both modulo 65536.
 * PARAM: epwm is not EPWM0 or EPWM1 (FULL); channel above 5, prescale outside 1..4096.
 * STATE: the module clock is off (FULL); the channel is running, or is the odd channel of a
 * complementary pair.
 * HW: a register does not read back; the channel is not configured.
 * State on failure: PARAM and STATE write nothing.
 * Caller: the output of the channel is disabled, unless it shall measure itself; times up to
 * 65535 counts, longer ones cannot be told apart. */
/* Level: PARAM[r] STATE[r] HW[r] */
SPL_Status EPWM_CaptureInit(EPWM_T *epwm, uint32_t channel, uint32_t prescale);

/* Counter values at the last rising and the last falling edge.
 * PARAM: epwm is not EPWM0 or EPWM1, rising or falling is NULL (FULL); channel above 5.
 * STATE: the module clock is off.
 * Caller: valid after the flag of the edge; read before the next edge of the same kind. */
/* Level: PARAM[F,r] */
SPL_Status EPWM_ReadCapture(EPWM_T *epwm, uint32_t channel, uint32_t *rising, uint32_t *falling);

/* Capture flags (EPWM_CAPTURE_*) that raise the interrupt of their pair; the mask is the whole
 * list.
 * PARAM: epwm is not EPWM0 or EPWM1 (FULL); captures has unknown bits.
 * STATE: the module clock is off (FULL); a channel without EPWM_CaptureInit.
 * Caller: same handlers as EPWM_EnableInterrupts; EPWM_ClearCaptureFlags first. */
/* Level: PARAM[r] STATE[r] */
SPL_Status EPWM_SetCaptureInterrupts(EPWM_T *epwm, uint32_t captures);

/* *captures = edges seen (EPWM_CAPTURE_*), *lost = edges whose latch was overwritten before its
 * flag was cleared. No side effect.
 * PARAM: epwm is not EPWM0 or EPWM1, captures or lost is NULL.
 * STATE: the module clock is off.
 * Caller: a lost bit disappears with its flag (EPWM_ClearCaptureFlags). */
/* Level: PARAM[F] */
SPL_Status EPWM_ReadCaptureFlags(EPWM_T *epwm, uint32_t *captures, uint32_t *lost);

/* Clears capture flags; others are not touched.
 * PARAM: epwm is not EPWM0 or EPWM1 (FULL); captures is empty or has unknown bits.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[r] */
SPL_Status EPWM_ClearCaptureFlags(EPWM_T *epwm, uint32_t captures);

#ifdef __cplusplus
}
#endif

#endif /* M460_EPWM_H */
