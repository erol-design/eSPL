#ifndef STM32H7_VREFBUF_H
#define STM32H7_VREFBUF_H
/* VREFBUF driver, v0.7d (Docs/v0.7_VREFBUF_CONTRACT.md): the voltage reference buffer (one instance, no instance argument).
 * RM0433 Rev 9 section 27.
 *
 * Caller duties (not checked by the driver): the bus clock (RCC_EnablePeriphClock(RCC_PERIPH_VREF); with the clock off every
 * write is lost and the API still answers SPL_OK), the VREF+ pin conflicts: VREFBUF_MODE_INTERNAL drives VREF+ (not allowed
 * when VREF+ is bonded with VDDA or an external source is on it), VREFBUF_MODE_OFF_PULLDOWN pulls VREF+ to VSSA (loads a
 * supply or an external reference), VREFBUF_MODE_EXTERNAL does not drive it. The minimum VDDA per scale is in the datasheet
 * (VREF+ <= VDDA); with too little VDDA VRR never rises and VREFBUF_ReadyStatus stays SPL_BUSY: give your wait a time limit
 * and an error path. Scale 3 (1.5 V) is not compatible with ADC and DAC. Change scale and mode only while no ADC / DAC uses
 * VREF+; after VRR is set calibrate the ADC again (the reference moved).
 *
 * Errata 2.11.1 (overshoot): ENVR must be set only when VREF+ is at least 1 V below the target VREFBUF_OUT. The change
 * VREFBUF_MODE_EXTERNAL -> VREFBUF_MODE_INTERNAL is exactly that case (an external reference leaves VREF+ charged): go
 * through VREFBUF_MODE_OFF_PULLDOWN (the internal pull-down discharges VREF+ only in that mode), wait until the capacitor is
 * discharged (the time is not in the RM), then VREFBUF_MODE_INTERNAL. Hold mode is unusable (ES0392 2.11.2): SetMode refuses
 * it (SPL_ERR_UNSUPPORTED) and a hold state written around the driver makes SetMode(INTERNAL) answer SPL_ERR_STATE.
 * Before Stop / Standby going back to VREFBUF_MODE_EXTERNAL is only a recommendation (the RM is silent).
 *
 * The mode numbers are NOT register bits. ENVR and HIZ are written together in one CSR store (the RM gives no order).
 * VRS is written only with ENVR = 0. The driver never writes TRIM. Status codes (METHOD 1.12): PARAM argument errors and
 * the STATE answers on software bits are SPL_REQUIRE (FULL only); UNSUPPORTED and the answers that report hardware state
 * (VREFBUF_ReadyStatus, VREFBUF_GetScale reserved code) are plain returns at every level. */
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* VREFBUF_SetScale: CSR.VRS codes. */
#define VREFBUF_SCALE_2V5 0U   /* ~2.5 V */
#define VREFBUF_SCALE_2V048 1U /* ~2.048 V */
#define VREFBUF_SCALE_1V8 2U   /* ~1.8 V */
#define VREFBUF_SCALE_1V5 3U   /* ~1.5 V: not compatible with ADC / DAC */

/* VREFBUF_SetMode / VREFBUF_GetMode (not register bits). */
#define VREFBUF_MODE_EXTERNAL 0U     /* ENVR = 0, HIZ = 1: buffer off, VREF+ input (reset mode) */
#define VREFBUF_MODE_INTERNAL 1U     /* ENVR = 1, HIZ = 0: buffer drives VREF+ */
#define VREFBUF_MODE_HOLD 2U         /* ENVR = 1, HIZ = 1: UNSUPPORTED (ES0392 2.11.2); GetMode can report it */
#define VREFBUF_MODE_OFF_PULLDOWN 3U /* ENVR = 0, HIZ = 0: buffer off, VREF+ pulled to VSSA */

    /* PARAM: scale > 3. STATE: ENVR = 1 (VRS is writable only with ENVR = 0). */
    SPL_Status VREFBUF_SetScale(uint32_t scale);
    /* PARAM: mode > 3. UNSUPPORTED: VREFBUF_MODE_HOLD. STATE: VREFBUF_MODE_INTERNAL from a hold state. */
    SPL_Status VREFBUF_SetMode(uint32_t mode);
    /* SPL_OK: ENVR = 1, HIZ = 0, VRR = 1. SPL_BUSY: same with VRR = 0. SPL_ERR_STATE: ENVR = 0 or hold (VRR is not defined). */
    SPL_Status VREFBUF_ReadyStatus(void);
    SPL_Status VREFBUF_GetTrim(uint32_t *trim);
    /* SPL_ERR_HW: a reserved VRS code (> 3) is read back. */
    SPL_Status VREFBUF_GetScale(uint32_t *scale);
    SPL_Status VREFBUF_GetMode(uint32_t *mode);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_VREFBUF_H */
