#ifndef STM32H7_OPAMP_H
#define STM32H7_OPAMP_H
/* OPAMP driver, v0.7e (Docs/v0.7_OPAMP_CONTRACT.md): OPAMP1 and OPAMP2 (one register block, OPAMP2 at +0x10). RM0433 Rev 9
 * section 29. TSTREF, FORCE_VP and OPAMP_OR are never written.
 *
 * Caller duties (not checked by the driver): the bus clock (RCC_EnablePeriphClock(RCC_PERIPH_OPAMP), bit OPAMPEN in
 * RCC_APB1HENR; with the clock off every write is lost and the API still answers SPL_OK), the pins in analog mode (OPAMP1:
 * VINP PB0, VINM0 PC5, VINM1 PA7, VOUT PC4; OPAMP2: VINP PE9, VINM0 PE8, VINM1 PG1, VOUT PE7); an enabled VOUT pad is
 * connected to the amplifier and cannot be a GPIO. Never Enable an OPAMP whose VOUT or inputs are not bonded out in the
 * package. The ADC reads the VOUT pad (OPAMP1 VOUT PC4 = ADC12 INP4), there is no internal-only route; the pad stays
 * analog and unloaded. VP_SEL = DAC: the DAC channel must be in an on-chip mode (DAC MODE 1 or 3); a disabled or pin-only
 * DAC leaves VINP floating and Config accepts that silently. PGA input must stay below VDDA / gain. During calibration the
 * VOUT load must not source or sink more than 500 uA. The calibration waits (tOFFTRIM up to 1 ms) and the start-up time are
 * the caller's. After Standby the registers are lost: configure and apply the trim again.
 *
 * No gain change while running: Config needs OPAEN = 0 and CALON = 0 (driver policy, stricter than the RM, which restricts
 * only OPAHSM). Disable during a calibration leaves CALON = 1: CalibrationExit before Enable or Config.
 *
 * Trim: USERTRIM = 1 selects the user codes of OTR and HSOTR for BOTH modes; write the codes of both modes (SetUserTrim
 * hs = 0 and hs = 1) or call UseFactoryTrim. Calibration (RM p.1112): Config (mode), Enable, CalibrationEnter(N), then
 * CalibrationSetTrim(N, 0..31) with a tOFFTRIM wait and CalibrationOutput until CALOUT turns 0 (N pair documented; the
 * direction of the P pair and of the high speed registers is not written in the RM), CalibrationSelect(P) likewise,
 * CalibrationExit.
 *
 * Status codes (METHOD 1.12): PARAM is an argument error; STATE answers depend on software-written bits (OPAEN, CALON) and
 * are SPL_REQUIRE (FULL only). ES0392 2.12.1 (OPAHSM unusable) concerns silicon Y / W only, refused at compile time. */
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* OPAMP_ConfigTypeDef.vm_sel (CSR.VM_SEL). */
#define OPAMP_VM_INM0 0U     /* inverting input pad INM0 */
#define OPAMP_VM_INM1 1U     /* inverting input pad INM1 */
#define OPAMP_VM_PGA 2U      /* internal feedback resistors (PGA) */
#define OPAMP_VM_FOLLOWER 3U /* output to inverting input */

/* OPAMP_ConfigTypeDef.vp_sel (CSR.VP_SEL). */
#define OPAMP_VP_GPIO 0U /* VINP pad */
#define OPAMP_VP_DAC 1U  /* dac_out1 (OPAMP1) / dac_out2 (OPAMP2) */

/* Calibration pair (CALSEL 11 = N, 01 = P). */
#define OPAMP_PAIR_N 0U
#define OPAMP_PAIR_P 1U

    typedef struct
    {
        uint8_t vm_sel;     /* OPAMP_VM_* */
        uint8_t vp_sel;     /* OPAMP_VP_* */
        uint8_t pga_gain;   /* PGA_GAIN code 0..15, only with OPAMP_VM_PGA (RM p.1114) */
        uint8_t high_speed; /* OPAHSM */
    } OPAMP_ConfigTypeDef;

    /* OPAEN = 0 and CALON = 0 (STATE otherwise). A zero structure is the reset configuration. */
    SPL_Status OPAMP_Config(OPAMP_TypeDef *opamp, const OPAMP_ConfigTypeDef *config);
    SPL_Status OPAMP_Enable(OPAMP_TypeDef *opamp);  /* STATE with CALON = 1 */
    SPL_Status OPAMP_Disable(OPAMP_TypeDef *opamp); /* keeps the configuration, CALON and USERTRIM */
    /* hs 0: OTR, hs 1: HSOTR. Writes the codes first, then USERTRIM = 1. STATE with CALON = 1. */
    SPL_Status OPAMP_SetUserTrim(OPAMP_TypeDef *opamp, uint32_t hs, uint32_t trim_p, uint32_t trim_n);
    SPL_Status OPAMP_GetTrim(OPAMP_TypeDef *opamp, uint32_t hs, uint32_t *trim_p, uint32_t *trim_n);
    SPL_Status OPAMP_UseFactoryTrim(OPAMP_TypeDef *opamp); /* USERTRIM = 0 */
    /* OPAEN = 1 and CALON = 0 (STATE otherwise). Two CSR writes: CALSEL + USERTRIM = 1, then CALON = 1. The calibrated mode
     * is the one in OPAHSM. The VOUT load stays below 500 uA. */
    SPL_Status OPAMP_CalibrationEnter(OPAMP_TypeDef *opamp, uint32_t pair);
    SPL_Status OPAMP_CalibrationSelect(OPAMP_TypeDef *opamp, uint32_t pair);               /* STATE: CALON = 0 */
    SPL_Status OPAMP_CalibrationSetTrim(OPAMP_TypeDef *opamp, uint32_t pair, uint32_t trim); /* STATE: CALON = 0 */
    SPL_Status OPAMP_CalibrationOutput(OPAMP_TypeDef *opamp, uint32_t *calout);            /* STATE: CALON = 0 */
    SPL_Status OPAMP_CalibrationExit(OPAMP_TypeDef *opamp);                                /* CALON = 0 */

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_OPAMP_H */
