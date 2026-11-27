#ifndef STM32H7_COMP_H
#define STM32H7_COMP_H
/* COMP driver, v0.7c (Docs/v0.7_COMP_CONTRACT.md): COMP1 and COMP2 (one register block). RM0433 Rev 9 section 28.
 *
 * Caller duties (not checked by the driver): the bus clock (RCC_EnablePeriphClock(RCC_PERIPH_COMP12); with the clock off
 * every write is lost and the API still answers SPL_OK; the analog path needs no APB clock, the NVIC path comp_it does, the
 * EXTI path comp_wkup does not; RCC_APB4LPENR.COMP12LPEN for Sleep, RCC_D3AMR.COMP12AMEN for CStop), the pins in analog mode
 * (COMP1: INP1 PB0, INP2 PB2, INM1 PB1, INM2 PC4; COMP2: INP1 PE9, INP2 PE11, INM1 PE10, INM2 PE7), the output pad as an
 * alternate function (COMP_SetOutputSource picks which comparator drives a shared pad), the DAC channel in an on-chip mode
 * for input_minus = 4 / 5 (DAC MODE 1 or 3; with MODE 3 the DAC pad cannot be an output, ES0392 2.2.19), VREFINT on for the
 * scaler inputs input_minus = 0..3 (no COMP specific enable bit exists; the internal reference must also stay on to wake
 * from Sleep / Stop), the start-up times of BOTH the comparator (after COMP_Enable) and, with input_minus = 0..3, the VREFINT scaler / bridge (after
 * the first COMP_Config / COMP_Enable that sets SCALEN / BRGEN; separate datasheet values, the driver never waits: wait for the
 * longer one before reading COMP_GetOutput, ANL-07) and the propagation delay (datasheet), the NVIC line (COMP_IRQn = 137, shared by both
 * comparators, handler COMP1_IRQHandler) and the EXTI lines (20 = COMP1, 21 = COMP2, configurable: the handler on the EXTI
 * path also clears the EXTI pending bit).
 *
 * Interrupt order: ClearFlag first (an old flag), then ITEN / Enable. The handler reads COMP_SR through COMP_GetFlag for
 * both channels and clears with COMP_ClearFlag. ICFR / SR behaviour with LOCK = 1 is not documented (HW-224). On the board C2IF
 * is set only with ITEN = 1 and it is level sensitive: ClearFlag while the output is still high sets it again at once, and a
 * flag set while the output was high stays after the output falls (HW-216). The handler therefore clears the flag only with the
 * output low, or disables ITEN first, or it will re-enter.
 *
 * Shared scaler: SCALEN / BRGEN of both channels feed one scaler (it is off only when both bits are clear). COMP_Config
 * checks the union of both channels and refuses a configuration that would remove a bit the other enabled channel needs.
 * LOCK: COMP_Lock makes the channel's CFGR and the common COMP_OR read-only until a system reset. Write COMP_OR
 * (COMP_SetOutputSource) BEFORE locking; locking with AFOP unwritten freezes COMP1_OUT on every shared pad. COMP_Lock needs
 * EN = 1. Every API that would write a locked register answers SPL_ERR_STATE.
 *
 * Status codes (METHOD 1.12): PARAM is an argument error; STATE answers depend on software-written bits (EN, LOCK, ITEN,
 * INMSEL, SCALEN, BRGEN, WINMODE) and are SPL_REQUIRE (FULL only). C1VAL / C2VAL are the output after POLARITY and BLANKING
 * (not before, unlike the G4 VALUE bit). Use the CMSIS names COMP_ICFR_C1IF / C2IF, COMP_CFGRx_*; COMP12_COMMON is not
 * used (it points at COMP2_BASE with a CFGR type). */
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* COMP_ConfigTypeDef.input_minus: CFGR.INMSEL codes. */
#define COMP_INM_VREF_QUARTER 0U /* 1/4 VREF_COMP (scaler and bridge on) */
#define COMP_INM_VREF_HALF 1U    /* 1/2 VREF_COMP (scaler and bridge on) */
#define COMP_INM_VREF_3QUARTER 2U /* 3/4 VREF_COMP (scaler and bridge on) */
#define COMP_INM_VREF 3U         /* VREF_COMP (scaler on) */
#define COMP_INM_DAC1 4U         /* DAC1 channel 1 output (comp_inm1) */
#define COMP_INM_DAC2 5U         /* DAC1 channel 2 output (comp_inm2) */
#define COMP_INM_PIN1 6U         /* COMP1_INM1 PB1 / COMP2_INM1 PE10 */
#define COMP_INM_PIN2 7U         /* COMP1_INM2 PC4 / COMP2_INM2 PE7 */

/* COMP_ConfigTypeDef.blanking: 0 none, 1 TIM1 OC5, 2 TIM2 OC3, 3 TIM3 OC3, 4 TIM3 OC4, 5 TIM8 OC5, 6 TIM15 OC1. */
#define COMP_BLANKING_MAX 6U

    typedef struct
    {
        uint8_t input_plus;       /* INPSEL 0 = INP1, 1 = INP2 */
        uint8_t input_minus;      /* INMSEL 0..7 (COMP_INM_*) */
        uint8_t hysteresis;       /* HYST 0..3 (none, low, medium, high) */
        uint8_t polarity;         /* POLARITY 0 / 1 */
        uint8_t blanking;         /* BLANKING 0..6 */
        uint8_t power_mode;       /* PWRMODE 0..3 (0 high speed, 1 / 2 medium, 3 ultra low power) */
        uint8_t interrupt_enable; /* ITEN */
        uint8_t scaler;           /* SCALEN (shared scaler) */
        uint8_t bridge;           /* BRGEN (shared bridge) */
        uint8_t window;           /* WINMODE, COMP2 only: COMP2 + input from COMP1's INPSEL */
    } COMP_ConfigTypeDef;

    /* Channel disabled and unlocked (STATE otherwise). A zero structure is the reset configuration. */
    SPL_Status COMP_Config(COMP_TypeDef *comp, const COMP_ConfigTypeDef *config);
    SPL_Status COMP_Enable(COMP_TypeDef *comp);  /* STATE when locked */
    SPL_Status COMP_Disable(COMP_TypeDef *comp); /* STATE when locked */
    SPL_Status COMP_GetOutput(COMP_TypeDef *comp, uint32_t *value);
    SPL_Status COMP_GetFlag(COMP_TypeDef *comp, uint32_t *flag);
    SPL_Status COMP_ClearFlag(COMP_TypeDef *comp); /* ICFR with exactly this channel's bit */
    SPL_Status COMP_ITConfig(COMP_TypeDef *comp, uint32_t enable); /* STATE when locked */
    /* COMP_OR.AFOP: bit n = 0 selects COMP1_OUT, 1 selects COMP2_OUT for the shared pad n (PA6, PA8, PB12, PE6, PE15, PG2, PG3,
     * PG4, PI1, PI4, PK2). STATE when either channel is locked. */
    SPL_Status COMP_SetOutputSource(COMP_TypeDef *comp, uint32_t mask);
    SPL_Status COMP_GetOutputSource(COMP_TypeDef *comp, uint32_t *mask);
    /* IRREVERSIBLE until a system reset. STATE with EN = 0. */
    SPL_Status COMP_Lock(COMP_TypeDef *comp);
    SPL_Status COMP_GetLockState(COMP_TypeDef *comp, uint32_t *locked);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_COMP_H */
