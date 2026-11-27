#ifndef STM32H7_RNG_H
#define STM32H7_RNG_H
#include <stddef.h>
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

/* True random number generator RNG (RM0433 Rev 9 section 34, Docs/v0.4B_RNG_RAMECC_CONTRACT.md).
 * One instance (RNG, 0x48021800, AHB2), so the APIs take no instance. Polling read, error report,
 * clock error and seed error handling. No static state, no waits (the fixed 12 word discard of
 * RNG_ClearSeedErrorFlag is a fixed operation count, not a wait). The RNG registers are accessed
 * with 32 bit single accesses only (RM0433 34.2).
 *
 * The driver is an entropy source, not a cryptographic module: no DRBG, no bit stream, no AIS-31 /
 * SP 800-90 claim (RM0433 34.3.5 "software post-processing"). H743 has no NIST configuration
 * registers (RM0433 Table 282 names some, section 34.7 lists CR / SR / DR only: HW-067).
 *
 * Usage: RCC_EnablePeriphClock(RCC_PERIPH_RNG), RNG kernel clock (RCC_SetRngKernelSource, HSI48
 * started and ready), RNG_ClockErrorDetectionConfig (RNGEN = 0), optional RNG_InterruptConfig,
 * RNG_Enable, then RNG_TryRead. On SPL_ERR_HW: RNG_GetErrorFlags, then RNG_ClearClockErrorFlag
 * (after the RNG clock is fixed) or RNG_ClearSeedErrorFlag. No automatic recovery.
 *
 * Check classes (METHOD 1.11): the argument / clock / RNGEN checks are validations (SPL_REQUIRE,
 * FULL only); every hardware result (SEIS, SECS, CEIS, CECS, DRDY, DR = 0) is a plain return at
 * every level.
 *
 * Caller duties (all APIs): the bus clock RCC_AHB2ENR.RNGEN is on (STATE otherwise at FULL);
 * serialize the callers (RNG_TryRead and RNG_ClearSeedErrorFlag must not run concurrently; an ISR
 * reader owns the RNG). RNG kernel clock RCC_D2CCIP2R.RNGSEL (HSI48 / PLL1Q / LSE / LSI): with
 * clock error detection on (CED = 0) the RNG clock must be above HCLK / 32 or CECS is always set
 * (RM0433 34.3.6), so LSE and LSI do not work with CED = 0 above about 1.05 MHz HCLK; CED = 1 hides
 * a clock error. HSI48 stops in Stop / Standby (RNG_CR is reset by a D2 DStandby exit): after such
 * an exit start again from the bus clock. Read at the pace where the 128 bit FIFO is drained after
 * 64 RNG clock cycles (RM0433 34.3.3). RCC_AHB2LPENR.RNGLPEN decides the RNG clock in CSleep. First
 * data after enable: 128..192 RNG + 213..426 AHB cycles (RM0433 34.5; the 213 vs 216 figure is
 * HW-069): the poll bound of RNG_TryRead is the caller's (WOULD_BLOCK).
 *
 * Code review notes (2026-11-18, documentation only, behavior unchanged; OPEN-RNG-B1 /
 * OPEN-RNG-B2): (1) SECS is a current status that may stay set for a while after SEIS is cleared
 * (RM0433 34.7.2, 34.3.3), but RNG_ClearSeedErrorFlag checks it right after the 12 word read, which
 * takes well under the time of 128 RNG clocks: a transient seed error can therefore end in
 * SPL_ERR_HW "seed error not recovered" although the source is healthy, and a second call then
 * finds both flags clear and returns OK ("nothing to recover") without a new discard sequence. A
 * read of DR while DRDY = 0 returns 0 and consumes no word. Do not treat a first ERR_HW as a
 * permanent source failure without trying again with RNG_TryRead (which checks SEIS / SECS on every
 * read). (2) RCC_StopOsc(RCC_OSC_HSI48) is not refused while the RNG kernel clock is HSI48 (the
 * reset selection): with CED = 0 the RNG then reports CECS / CEIS; with CED = 1 no flag is raised
 * and RNG_TryRead returns SPL_WOULD_BLOCK forever. Do not stop HSI48 while the RNG is in use.
 *
 * Provisional user decisions (contract UD-1..UD-4, OPEN-N-1, not yet decided): UD-1 the kernel
 * clock selector lives in the RCC module; UD-2 split API (no RNG_Init); UD-3 the success criterion
 * of RNG_ClearSeedErrorFlag is SEIS = 0 and SECS = 0, RNG_TryRead never reads DR with a seed or
 * clock error flag, and RNG_ClearSeedErrorFlag needs RNGEN = 1; UD-4 RNGEN = 1 in
 * RNG_ClockErrorDetectionConfig is a validation; OPEN-N-1 the name RNG_ClearSeedErrorFlag. */

#ifdef __cplusplus
extern "C"
{
#endif

/* RNG_SR error bits reported by RNG_GetErrorFlags: seed error interrupt status (SEIS) and current
 * status (SECS), clock error interrupt status (CEIS) and current status (CECS). */
#define RNG_ERRORS_ALL (RNG_SR_SEIS | RNG_SR_CEIS | RNG_SR_SECS | RNG_SR_CECS)

/* Number of RNG_DR words discarded by RNG_ClearSeedErrorFlag (RM0433 34.3.7). */
#define RNG_RECOVERY_DISCARD_WORDS 12U

/* RNG-1: enable = 1: CED = 0 (clock error detection on, reset value); enable = 0: CED = 1
 * (off). Writes the CED bit only (IE kept, reserved bits 0). PARAM: enable > 1. STATE: RNG bus
 * clock off; RNGEN = 1 (RM0433 34.7.1: CED does not change on the fly; provisional UD-4, a
 * validation). Not checked (caller): with CED = 0 the RNG clock must be above HCLK / 32. Recovery:
 * RNG_Disable, this call, RNG_Enable. */
/* Level: PARAM[F] STATE[F] */
SPL_Status RNG_ClockErrorDetectionConfig(uint8_t enable);
/* RNG-2: RNGEN = 1. CED and IE are kept, reserved bits 0. Stale SEIS / CEIS are not cleared (the
 * next RNG_TryRead reports them). STATE: RNG bus clock off. The first data takes time (RM0433
 * 34.5): poll with RNG_TryRead. */
/* Level: STATE[F] */
SPL_Status RNG_Enable(void);
/* RNG-2: RNGEN = 0 (power saving after DRDY, RM0433 34.3.8). CED and IE are kept. Words already in
 * the output buffer stay readable; a start-up in progress resumes at the next RNG_Enable. Flags
 * are not cleared. STATE: RNG bus clock off. */
/* Level: STATE[F] */
SPL_Status RNG_Disable(void);
/* RNG-3: IE = 1 / 0 (DRDY, SEIS and CEIS share RNG_IRQn; the interrupt is only raised while RNGEN =
 * 1, RM0433 34.4). CED and RNGEN are kept. PARAM: enable > 1. STATE: RNG bus clock off. Caller:
 * NVIC enable and priority of RNG_IRQn and the handler (RNG_TryRead, or the error handling); a
 * stale flag with IE = 1 raises the interrupt at once; DRDY stays high until the four words are
 * read. */
/* Level: PARAM[F] STATE[F] */
SPL_Status RNG_InterruptConfig(uint8_t enable);
/* RNG-4: polling read (RM0433 34.3.5). SR is read once, CR at most once, DR only after a clean SR
 * and DRDY = 1. SPL_ERR_HW (every level, DR not read, *value unchanged): SEIS, SECS or CEIS set, or
 * CECS set while CED = 0 (a recovered seed error with SEIS = 1 is an error too: the buffer may hold
 * a word made before the fault). SPL_WOULD_BLOCK (every level): no error and DRDY = 0, also while
 * RNGEN = 0 (buffered words can still raise DRDY; the caller bounds the poll and calls RNG_Enable
 * when it expires). SPL_ERR_HW also when DR reads 0 although DRDY was 1 (a seed error between the
 * SR and the DR read, RM0433 34.7.3): that one word is consumed (it was zero, never valid data) and
 * *value is unchanged; RNG_GetErrorFlags = 0 then means a legitimate zero word (probability
 * 2^-32): call again. *value is written on SPL_OK only. PARAM: NULL value. STATE: RNG bus clock
 * off. Read side effect: one RNG_DR read on the OK and DR = 0 paths. Recovery: SPL_ERR_HW ->
 * RNG_GetErrorFlags, seed error -> RNG_ClearSeedErrorFlag, clock error -> fix the clock +
 * RNG_ClearClockErrorFlag. */
/* Level: PARAM[F] STATE[F] HW[r] WOULD_BLOCK[r] */
SPL_Status RNG_TryRead(uint32_t *value);
/* RNG-5: *errors = RNG_SR & RNG_ERRORS_ALL (raw: CECS is not masked with CED, it is valid only
 * while CED = 0, RM0433 34.7.2). No side effect. Written on SPL_OK only. PARAM: NULL errors. STATE:
 * RNG bus clock off. */
/* Level: PARAM[F] STATE[F] */
SPL_Status RNG_GetErrorFlags(uint32_t *errors);
/* RNG-6: clears CEIS (rc_w0: the store SR = RNG_SR_SEIS writes 1 to SEIS = keep, 0 to CEIS =
 * clear), then reads SR back (METHOD 1.7). SEIS is not touched. Always SPL_OK: a clock that is
 * still wrong keeps CECS set and the next RNG_TryRead returns SPL_ERR_HW (CED = 0). Caller: fix the
 * RNG clock first (RM0433 34.3.7). STATE: RNG bus clock off. */
/* Level: STATE[F] */
SPL_Status RNG_ClearClockErrorFlag(void);
/* RNG-7: seed error recovery sequence of RM0433 34.3.7: nothing is done (no write) when SEIS and
 * SECS are both 0; otherwise SEIS is cleared (CEIS written 1 = no effect), 12 RNG_DR words are read
 * and discarded (no DRDY wait, no SR poll), then SR is read: SPL_OK when SEIS = 0 and SECS = 0
 * (provisional UD-3: stricter than the RM, which names SEIS only), else SPL_ERR_HW (a persistent
 * noise source fault or an insufficient discard: HW-071). State on SPL_ERR_HW: SEIS written, 12
 * words consumed, CEIS and CR untouched. The way out after SPL_ERR_HW is the caller's: retry later,
 * or RNG_Disable + RNG_Enable (not an RM recovery, HW-071), or RCC_AssertPeriphReset +
 * RCC_ReleasePeriphReset (RNG) + clocks + configuration. Concurrent RNG_TryRead consumes words:
 * serialize. STATE: RNG bus clock off; RNGEN = 0 (provisional UD-3 c: no new word is produced while
 * the RNG is disabled, a "recovered" answer would be false). Name provisional (OPEN-N-1). */
/* Level: STATE[F] HW[r] */
SPL_Status RNG_ClearSeedErrorFlag(void);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_RNG_H */
