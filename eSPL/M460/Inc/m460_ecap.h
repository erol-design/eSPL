#ifndef M460_ECAP_H
#define M460_ECAP_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* Input capture timer driver, ECAP0..ECAP3 (TRM M463/M467 Rev 1.03 section 6.18,
 * Docs/v0.1_ECAP_CONTRACT.md).
 *
 * One 24-bit up counter and three inputs. An edge of an input copies the counter to the capture
 * value of that input and sets its flag; on request it sets the counter back to 0.
 * Bring-up: module clock, pins (or an internal source), ECAP_StructInit, ECAP_Init, ECAP_Enable.
 * Time: one count = `divider` clocks of the bus clock of the module (PCLK).
 * Free running counter: the time between two edges is their difference modulo 2^24. Counter set
 * back by every edge of an input: the capture value of that input is the time since its last edge.
 * Not in v0.1: reload from the compare register, counting the edges of an input.
 *
 * Check level: instance, NULL and module clock checks are FULL only; values, masks and the "only
 * while disabled" rules are checked at every level.
 * Interrupts: the driver does not touch the NVIC; the caller enables the line of the module. A flag
 * is set with its interrupt off too: a handler looks only at the events it has enabled.
 *
 * Overflow: the driver does not count wraps of the 24-bit counter. The caller enables and handles
 * ECAP_FLAG_OVERFLOW (or bounds the time between edges below 2^24 counts) wherever an interval can
 * be longer: else a long interval reads as a short one.
 *
 * Concurrency: one context per module for the writing functions. ECAP_ReadCapture, ECAP_ReadFlags
 * and ECAP_ClearFlags may be called from the interrupt of the module. */

#define ECAP_CHANNEL_COUNT 3U
#define ECAP_COUNT_MAX 0x00FFFFFFU

/* Input of a channel. */
#define ECAP_SOURCE_PIN 0U  /* ECAPn_ICx */
#define ECAP_SOURCE_ACMP 1U /* channel 0: output of ACMP0, channel 1: of ACMP1 */
#define ECAP_SOURCE_EQEI 2U /* input A, B, index of EQEIn for channel 0, 1, 2; units 0 and 1 */

/* Edge that captures. */
#define ECAP_EDGE_RISING 0U
#define ECAP_EDGE_FALLING 1U
#define ECAP_EDGE_BOTH 2U

/* Noise filter of the inputs: a level must last 4 samples; one sample per DIVn bus clocks. */
#define ECAP_FILTER_DIV1 0U
#define ECAP_FILTER_DIV2 1U
#define ECAP_FILTER_DIV4 2U
#define ECAP_FILTER_DIV16 3U
#define ECAP_FILTER_DIV32 4U
#define ECAP_FILTER_DIV64 5U
#define ECAP_FILTER_OFF 8U

/* Flags. */
#define ECAP_FLAG_CAPTURE(n) (1UL << (n))
#define ECAP_FLAG_COMPARE (1UL << 4)
#define ECAP_FLAG_OVERFLOW (1UL << 5)
#define ECAP_FLAGS_ALL 0x00000037UL

typedef struct
{
    uint32_t enabled; /* 0 or 1; the other fields are ignored with 0 */
    uint32_t source;  /* ECAP_SOURCE_* */
    uint32_t edge;    /* ECAP_EDGE_* */
    uint32_t restart; /* 1: the edge sets the counter to 0 after the capture */
} ECAP_ChannelTypeDef;

typedef struct
{
    uint32_t divider; /* 1, 4, 16, 32, 64, 96, 112 or 128 bus clocks per count */
    uint32_t filter;  /* ECAP_FILTER_* */
    uint32_t
        compare; /* 0: off; 1..0xFFFFFF: ECAP_FLAG_COMPARE at this count; needed by its interrupt */
    uint32_t compareRestart; /* 1: the compare match sets the counter to 0 */
    ECAP_ChannelTypeDef channel[ECAP_CHANNEL_COUNT];
    uint32_t interrupts; /* ECAP_FLAG_* that raise the interrupt */
} ECAP_InitTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* Fills cfg: one count per clock, filter with one sample per clock, compare off, all channels off
 * (pin, rising edge, no restart), no interrupt.
 * PARAM: cfg is NULL.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status ECAP_StructInit(ECAP_InitTypeDef *cfg);

/* Writes the whole configuration of a disabled module: counter 0, flags cleared, still disabled.
 * PARAM: ecap is not ECAP0..ECAP3, cfg is NULL (FULL); a value is not allowed, compareRestart
 * or ECAP_FLAG_COMPARE as interrupt without a compare value, the interrupt of a channel that is not
 * enabled, ECAP_SOURCE_ACMP for channel 2, ECAP_SOURCE_EQEI for ECAP2 or ECAP3.
 * STATE: the module clock is off (FULL); the module is enabled.
 * HW: a register does not read back.
 * State on failure: PARAM and STATE write nothing. HW: inputs and interrupts are off, ECAP_Enable
 * answers STATE until ECAP_Init succeeds (a control register that takes no value cannot be marked).
 * Caller: an internal source needs its own driver; pins are set with SYS_SetPinFunction. */
/* Level: PARAM[F,r] STATE[r] HW[r] */
SPL_Status ECAP_Init(ECAP_T *ecap, const ECAP_InitTypeDef *cfg);

/* Starts the counter from its present value and the capture.
 * PARAM: ecap is not ECAP0..ECAP3.
 * STATE: the module clock is off (FULL); the last ECAP_Init answered HW.
 * Caller: ECAP_Init was called; the registers cannot tell a module that never had it from one that
 * only counts. An input that is high at the start gives a rising edge:
 * ignore the first capture of a channel. */
/* Level: STATE[r] */
SPL_Status ECAP_Enable(ECAP_T *ecap);

/* Stops the counter and the capture; counter, capture values and flags stay.
 * PARAM: ecap is not ECAP0..ECAP3.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: - */
SPL_Status ECAP_Disable(ECAP_T *ecap);

/* *value = the counter at the last selected edge of the channel. No side effect.
 * PARAM: ecap is not ECAP0..ECAP3, value is NULL (FULL); channel above 2.
 * STATE: the module clock is off.
 * Caller: valid after ECAP_FLAG_CAPTURE(channel); clear the flag first, then read. The chip does
 * not report a value that was overwritten before it was read. */
/* Level: PARAM[F,r] */
SPL_Status ECAP_ReadCapture(ECAP_T *ecap, uint32_t channel, uint32_t *value);

/* *count = the counter now.
 * PARAM: ecap is not ECAP0..ECAP3, count is NULL.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status ECAP_GetCount(ECAP_T *ecap, uint32_t *count);

/* *levels = the inputs behind the filter, bit n = channel n. No side effect.
 * PARAM: ecap is not ECAP0..ECAP3, levels is NULL.
 * STATE: the module clock is off.
 * Caller: with ECAP_EDGE_BOTH the level tells the direction of the last edge, if no other came. */
/* Level: PARAM[F] */
SPL_Status ECAP_ReadLevels(ECAP_T *ecap, uint32_t *levels);

/* *flags = ECAP_FLAG_*. No side effect.
 * PARAM: ecap is not ECAP0..ECAP3, flags is NULL.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status ECAP_ReadFlags(ECAP_T *ecap, uint32_t *flags);

/* Clears the flags of the mask.
 * PARAM: ecap is not ECAP0..ECAP3 (FULL); flags is empty or has bits outside ECAP_FLAGS_ALL.
 * STATE: the module clock is off.
 * Caller: interrupt handlers ECAP0_IRQHandler..ECAP3_IRQHandler. */
/* Level: PARAM[r] */
SPL_Status ECAP_ClearFlags(ECAP_T *ecap, uint32_t flags);

#ifdef __cplusplus
}
#endif

#endif /* M460_ECAP_H */
