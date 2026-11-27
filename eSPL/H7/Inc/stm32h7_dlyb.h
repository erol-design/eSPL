#ifndef STM32H7_DLYB_H
#define STM32H7_DLYB_H
/* DLYB driver, v0.8 (Docs/v0.8_QUADSPI_DLYB_CONTRACT.md): the delay block that de-phases the clock of the QUADSPI or of an
 * SDMMC (three instances: DLYB_QUADSPI, DLYB_SDMMC1, DLYB_SDMMC2; any other pointer is SPL_ERR_PARAM). RM0433 Rev 9 section 24.
 *
 * No handle, no static state, no function waits. Register rules (RM Table 204): DEN = 0 and SEN = 0: output clock = input clock;
 * SEN = 1: output clock DISABLED, UNIT and SEL writable (and only then), the length sampler runs; DEN = 1 and SEN = 0: output
 * clock = the selected phase. A QUADSPI is not clocked while its DLYB has SEN = 1: the DLYB_QUADSPI writers that change DEN or SEN
 * refuse (SPL_ERR_STATE) while QUADSPI_SR.BUSY = 1 (QSPI_Abort + QSPI_AbortPoll first; a memory-mapped bank keeps BUSY = 1).
 * Caller duties: the bus clock (RCC_PERIPH_QSPI clocks the DLYB_QUADSPI, the SDMMC clock the SDMMC ones); a clock input must run
 * during the whole tuning; the delay depends on voltage and temperature (retune); bound every wait on SPL_BUSY with your own
 * time limit.
 *
 * Tuning (RM 24.3.4 / 24.3.5): DLYB_BeginTuning (DEN, SEN, SEL = 12), then for unit = 0..127: DLYB_SetUnit, DLYB_PollLength until
 * not SPL_BUSY, DLYB_CalcPeriodUnits; stop at SPL_OK (n unit delays span one input period); DLYB_SetPhase (sel <= n),
 * DLYB_EndTuning. Status codes (METHOD 1.12): PARAM and the STATE answers on software bits (SEN, DEN) are SPL_REQUIRE (FULL
 * only); the QUADSPI busy answer, the length-valid answer (SPL_BUSY) and the period answer are plain returns. */
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

#ifdef __cplusplus
extern "C"
{
#endif

typedef struct
{
    uint32_t den;  /* CR.DEN. */
    uint32_t sen;  /* CR.SEN. */
    uint32_t unit; /* CFGR.UNIT 0..127. */
    uint32_t sel;  /* CFGR.SEL 0..15 as read (the API writes 0..12). */
    uint32_t lngf; /* CFGR.LNGF: 1 when lng is valid. */
    uint32_t lng;  /* CFGR.LNG 12 bits. */
} DLYB_ConfigTypeDef;

/* CR |= DEN (SEN kept). With SEN = 0 the output becomes the phase in SEL (the reset value 0 is the input clock). */
/* Level: PARAM[F] STATE[r] */
SPL_Status DLYB_Enable(DLYB_TypeDef *instance);
/* CR = 0 (DEN = SEN = 0): output = input clock. */
/* Level: PARAM[F] STATE[r] */
SPL_Status DLYB_Disable(DLYB_TypeDef *instance);
/* CR = DEN | SEN (output disabled, length sampler on), then SEL = 12 (all delay cells; UNIT kept). */
/* Level: PARAM[F] STATE[r] */
SPL_Status DLYB_BeginTuning(DLYB_TypeDef *instance);
/* CFGR.UNIT = unit (0..127; SEL kept). SPL_ERR_STATE while SEN = 0. LNGF is not valid until the new length is sampled
 * (DLYB_PollLength). */
/* Level: PARAM[F] STATE[F] */
SPL_Status DLYB_SetUnit(DLYB_TypeDef *instance, uint32_t unit);
/* *lng = CFGR.LNG (12 bits). SPL_BUSY while LNGF = 0 (the value is not valid; no timeout here). SPL_ERR_STATE while SEN = 0. */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status DLYB_PollLength(DLYB_TypeDef *instance, uint32_t *lng);
/* Pure: RM 24.3.4 steps 4 and 5 on a valid LNG value. SPL_OK: the delay line spans one input period; *n = the highest N in 0..10
 * with LNG[N] = 1 (the number of unit delays of one period). SPL_ERR_STATE: not (LNG[10:0] != 0 and not both LNG[11] and LNG[10]):
 * the line does not span a period yet (raise UNIT). *n is not written on error. */
/* Level: PARAM[F] STATE[r] */
SPL_Status DLYB_CalcPeriodUnits(uint32_t lng, uint32_t *n);
/* CFGR.SEL = sel (0..12; UNIT kept): output phase = input + sel x unit delay. SPL_ERR_STATE while SEN = 0. */
/* Level: PARAM[F] STATE[F] */
SPL_Status DLYB_SetPhase(DLYB_TypeDef *instance, uint32_t sel);
/* CR = DEN (SEN cleared): the output clock opens on the selected phase. SPL_ERR_STATE while DEN = 0. OK without a write when SEN
 * is already 0. */
/* Level: PARAM[F] STATE[F,r] */
SPL_Status DLYB_EndTuning(DLYB_TypeDef *instance);
/* Reads CR and CFGR (no side effects). */
/* Level: PARAM[F] */
SPL_Status DLYB_GetConfig(DLYB_TypeDef *instance, DLYB_ConfigTypeDef *cfg);

#ifdef __cplusplus
}
#endif
#endif /* STM32H7_DLYB_H */
