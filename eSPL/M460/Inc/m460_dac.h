#ifndef M460_DAC_H
#define M460_DAC_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* Digital to analog converter driver, DAC0 and DAC1 (TRM M463/M467 Rev 1.03 section 6.45,
 * Docs/v0.1_DAC_CONTRACT.md).
 *
 * Output = VREF * code / 4096 (8 bits: / 256). Every value starts a conversion that lasts
 * `settleClocks` bus clocks; the chip does not measure the output, the time is only counted.
 * Bring-up: VREF stable, module clock (one for both), pin DACn_OUT as analog input with its
 * digital output off (never a GPIO output: DAC_Init drives the first value at once and two drivers
 * would fight; the driver does not check the pin), DAC_CalcSettleClocks, DAC_StructInit, DAC_Init,
 * DAC_Write. A comparator that uses the DAC as input sees
 * the pin as well: nothing else may drive it (HW-048).
 * With a trigger, DAC_Write only stores the next value; the trigger puts it out.
 * Waveform by PDMA: DAC_Init with a trigger, start the PDMA channel (PDMA_REQUEST_DACn_TX,
 * destination &dac->DAT fixed, 16 or 32 bits), DAC_DmaEnable, then start the trigger source.
 * Not in v0.1: left aligned data, trigger by EPWM, PDMA in group mode.
 *
 * Check level: instance, NULL and module clock checks are FULL only; values, masks and the "only
 * while off" rule are checked at every level.
 * Interrupts: the driver does not touch the NVIC; the caller enables DAC_IRQn. A flag is set with
 * its interrupt off too: a handler looks only at the events it has enabled.
 *
 * Concurrency: one context per converter; the pair functions use both. */

#define DAC_SETTLE_CLOCKS_MAX 1023U

/* Start of a conversion. */
#define DAC_TRIGGER_WRITE 0U    /* DAC_Write itself */
#define DAC_TRIGGER_SOFTWARE 1U /* DAC_Trigger */
#define DAC_TRIGGER_PIN_LOW 2U  /* level or edge of the pin DACn_ST */
#define DAC_TRIGGER_PIN_HIGH 3U
#define DAC_TRIGGER_PIN_FALLING 4U
#define DAC_TRIGGER_PIN_RISING 5U
#define DAC_TRIGGER_TIMER0 6U /* TIMER_TRIGGER_DAC in the timer */
#define DAC_TRIGGER_TIMER1 7U
#define DAC_TRIGGER_TIMER2 8U
#define DAC_TRIGGER_TIMER3 9U

/* Flags. */
#define DAC_FLAG_DONE (1UL << 0) /* settling time over */
#define DAC_FLAG_UNDERRUN                                                                          \
    (1UL << 1)                   /* trigger before the PDMA delivered: PDMA requests stopped       \
                                  */
#define DAC_FLAG_BUSY (1UL << 8) /* settling time runs; read only */
#define DAC_FLAGS_CLEARABLE 0x3UL

typedef struct
{
    uint32_t bits;         /* 12 or 8 */
    uint32_t bypass;       /* 0: output buffer, drives a load; 1: bypassed, 10 kOhm, full range */
    uint32_t settleClocks; /* 1..1023 bus clocks */
    uint32_t trigger;      /* DAC_TRIGGER_* */
    uint32_t initial;      /* first value, put out by DAC_Init */
    uint32_t interrupts;   /* DAC_FLAG_DONE, DAC_FLAG_UNDERRUN or 0 */
} DAC_InitTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* Fills cfg: 12 bits, buffer on, 1023 clocks, conversion by DAC_Write, initial value 0, no
 * interrupt.
 * PARAM: cfg is NULL.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status DAC_StructInit(DAC_InitTypeDef *cfg);

/* *clocks = the smallest number of bus clocks that is more than the settling time.
 * PARAM: clocks is NULL (FULL); clockHz or microseconds is 0; more than 1023 clocks.
 * State on failure: *clocks is not changed.
 * Caller: clockHz = PCLK1. Data sheet: 8 us for a full step, 1 us between neighbour codes. At more
 * than 127 MHz of clock 8 us do not fit: the caller adds the rest of the time after DAC_FLAG_DONE.
 */
/* Level: PARAM[F,r] */
SPL_Status DAC_CalcSettleClocks(uint32_t clockHz, uint32_t microseconds, uint32_t *clocks);

/* Configures a converter that is off, switches it on and puts out cfg->initial. Flags are clear
 * except those of this first conversion.
 * PARAM: dac is not DAC0 or DAC1, cfg is NULL (FULL); a value is not allowed.
 * STATE: the module clock is off (FULL); the converter is on (DAC_Disable), or DAC1 belongs to the
 * group of DAC0.
 * HW: a register does not read back; the converter is switched off: value, trigger, PDMA and group
 * calls answer STATE.
 * State on failure: PARAM and STATE write nothing.
 * Caller: VREF is stable. The chip has no ready flag: wait the settling time of a full step (data
 * sheet: 8 us) before the first value is used. */
/* Level: PARAM[F,r] STATE[r] HW[r] */
SPL_Status DAC_Init(DAC_T *dac, const DAC_InitTypeDef *cfg);

/* Switches the converter off: no output, interrupts, trigger, PDMA requests and group off.
 * PARAM: dac is not DAC0 or DAC1 (FULL).
 * STATE: the module clock is off (FULL); DAC1 in a group: DAC_Disable(DAC0) ends it first.
 * Caller: the pin floats afterwards; stop the PDMA channel after this call. */
/* Level: STATE[r] */
SPL_Status DAC_Disable(DAC_T *dac);

/* Next value, right aligned. DAC_TRIGGER_WRITE: put out at once, else at the next trigger.
 * PARAM: dac is not DAC0 or DAC1 (FULL); value above 4095, with 8 bits above 255.
 * STATE: the module clock is off (FULL); the converter is off.
 * Caller: a value during the settling time of the last one starts the time again. */
/* Level: PARAM[r] STATE[r] */
SPL_Status DAC_Write(DAC_T *dac, uint32_t value);

/* Software trigger (DAC_TRIGGER_SOFTWARE).
 * PARAM: dac is not DAC0 or DAC1 (FULL).
 * STATE: the module clock is off (FULL); the converter is off, has another trigger, or is DAC1 in a
 * group (trigger DAC0).
 * Caller: none */
/* Level: STATE[r] */
SPL_Status DAC_Trigger(DAC_T *dac);

/* *value = the code at the output now.
 * PARAM: dac is not DAC0 or DAC1, value is NULL.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status DAC_ReadOutput(DAC_T *dac, uint32_t *value);

/* PDMA requests on; an old under-run is cleared. One request per trigger, with DAC_TRIGGER_WRITE
 * one request per settling time.
 * PARAM: dac is not DAC0 or DAC1 (FULL).
 * STATE: the module clock is off (FULL); the converter is off; a group is enabled.
 * HW: the enable does not read back.
 * Caller: the PDMA channel is started first. After DAC_FLAG_UNDERRUN the output keeps the last
 * value: DAC_DmaDisable, new PDMA block, DAC_DmaEnable. */
/* Level: STATE[r] HW[r] */
SPL_Status DAC_DmaEnable(DAC_T *dac);

/* PDMA requests off.
 * PARAM: dac is not DAC0 or DAC1 (FULL).
 * STATE: the module clock is off (FULL); DAC1 in a group.
 * Caller: before the PDMA channel is stopped. */
/* Level: STATE[r] */
SPL_Status DAC_DmaDisable(DAC_T *dac);

/* Both converters change together: DAC1 follows the settings and triggers of DAC0.
 * STATE: the module clock is off (FULL); a converter is off; the widths differ; PDMA requests are
 * on.
 * HW: the group does not read back.
 * Caller: DAC_Disable(DAC0) ends the group; DAC1 then stays on with its own settings. */
/* Level: STATE[r] HW[r] */
SPL_Status DAC_GroupEnable(void);

/* Next values of a group, one register write.
 * PARAM: a value above 4095, with 8 bits above 255.
 * STATE: the module clock is off (FULL); the group is not enabled.
 * Caller: none */
/* Level: PARAM[r] STATE[r] */
SPL_Status DAC_WritePair(uint32_t value0, uint32_t value1);

/* *flags = DAC_FLAG_*. No side effect.
 * PARAM: dac is not DAC0 or DAC1, flags is NULL.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status DAC_ReadFlags(DAC_T *dac, uint32_t *flags);

/* Clears DAC_FLAG_DONE and / or DAC_FLAG_UNDERRUN.
 * PARAM: dac is not DAC0 or DAC1 (FULL); flags has none of the two or an unknown bit.
 * DAC_FLAG_BUSY is ignored: the result of DAC_ReadFlags may be given back as it is.
 * STATE: the module clock is off.
 * Caller: one handler DAC_IRQHandler for both converters. */
/* Level: PARAM[r] */
SPL_Status DAC_ClearFlags(DAC_T *dac, uint32_t flags);

#ifdef __cplusplus
}
#endif

#endif /* M460_DAC_H */
