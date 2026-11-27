#ifndef STM32H7_DBGMCU_H
#define STM32H7_DBGMCU_H
#include <stddef.h>
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

/* Debug MCU unit (RM0433 Rev 9 section 60.5.8, Docs/v0.2_DBGMCU_CONTRACT.md).
 *
 * H7 difference: there is no RCC clock bit for DBGMCU. It sits in the DAPCLK domain, which only the
 * debugger enables (RM0433 60.3.3). Writing APIs read the register back and return SPL_ERR_HW when
 * the value did not stick. Without a debugger, a read of DBGMCU_IDC may return 0 or (undefined in
 * the RM) raise a bus fault: OPEN-DBG-7, measured at G6.
 *
 * Silicon revision source (PLAN section 5 question 6, HW-011): the integrator declares the silicon
 * revision at compile time. Revision-dependent code takes the revision only from
 * DBGMCU_GetRevision() and forwards its error status unchanged. */

#if !defined(SPL_H7_SILICON_REV)
#error "SPL_H7_SILICON_REV must be defined: 0x2001U (rev X), 0x2003U (rev V) or 0x2007U (rev T)"
#elif (SPL_H7_SILICON_REV != 0x2001U) && (SPL_H7_SILICON_REV != 0x2003U) &&                        \
    (SPL_H7_SILICON_REV != 0x2007U)
#error "SPL_H7_SILICON_REV: only 0x2001U, 0x2003U, 0x2007U are supported (rev Y/W 0x1003 is not)"
#endif

/* REV_ID of silicon revision T (CCL-2 YAP-08: one named constant instead of 0x2007U in four files). */
#define DBGMCU_REV_T 0x2007U

#ifdef __cplusplus
extern "C"
{
#endif

/* DEV_ID of STM32H742/743/753/750 (RM0433 60.5.8). */
#define DBGMCU_DEV_ID_H743 0x450U

/* Freeze identifier: register index in bits 7:5, bit position in bits 4:0.
 * Register index: 0 = APB3FZ1, 1 = APB1LFZ1, 2 = APB2FZ1, 3 = APB4FZ1, 4 = APB1HFZ1 (removed from
 * RM0433 Rev 4, HW-004: only used to return SPL_ERR_UNSUPPORTED). */
#define DBGMCU_FREEZE_ID(reg, bit) ((((uint32_t)(reg)) << 5U) | ((uint32_t)(bit)))
typedef enum
{
    DBGMCU_FREEZE_WWDG1 = DBGMCU_FREEZE_ID(0, DBGMCU_APB3FZ1_DBG_WWDG1_Pos),
    DBGMCU_FREEZE_TIM2 = DBGMCU_FREEZE_ID(1, DBGMCU_APB1LFZ1_DBG_TIM2_Pos),
    DBGMCU_FREEZE_TIM3 = DBGMCU_FREEZE_ID(1, DBGMCU_APB1LFZ1_DBG_TIM3_Pos),
    DBGMCU_FREEZE_TIM4 = DBGMCU_FREEZE_ID(1, DBGMCU_APB1LFZ1_DBG_TIM4_Pos),
    DBGMCU_FREEZE_TIM5 = DBGMCU_FREEZE_ID(1, DBGMCU_APB1LFZ1_DBG_TIM5_Pos),
    DBGMCU_FREEZE_TIM6 = DBGMCU_FREEZE_ID(1, DBGMCU_APB1LFZ1_DBG_TIM6_Pos),
    DBGMCU_FREEZE_TIM7 = DBGMCU_FREEZE_ID(1, DBGMCU_APB1LFZ1_DBG_TIM7_Pos),
    DBGMCU_FREEZE_TIM12 = DBGMCU_FREEZE_ID(1, DBGMCU_APB1LFZ1_DBG_TIM12_Pos),
    DBGMCU_FREEZE_TIM13 = DBGMCU_FREEZE_ID(1, DBGMCU_APB1LFZ1_DBG_TIM13_Pos),
    DBGMCU_FREEZE_TIM14 = DBGMCU_FREEZE_ID(1, DBGMCU_APB1LFZ1_DBG_TIM14_Pos),
    DBGMCU_FREEZE_LPTIM1 = DBGMCU_FREEZE_ID(1, DBGMCU_APB1LFZ1_DBG_LPTIM1_Pos),
    DBGMCU_FREEZE_I2C1_SMBUS = DBGMCU_FREEZE_ID(1, DBGMCU_APB1LFZ1_DBG_I2C1_Pos),
    DBGMCU_FREEZE_I2C2_SMBUS = DBGMCU_FREEZE_ID(1, DBGMCU_APB1LFZ1_DBG_I2C2_Pos),
    DBGMCU_FREEZE_I2C3_SMBUS = DBGMCU_FREEZE_ID(1, DBGMCU_APB1LFZ1_DBG_I2C3_Pos),
    DBGMCU_FREEZE_TIM1 = DBGMCU_FREEZE_ID(2, DBGMCU_APB2FZ1_DBG_TIM1_Pos),
    DBGMCU_FREEZE_TIM8 = DBGMCU_FREEZE_ID(2, DBGMCU_APB2FZ1_DBG_TIM8_Pos),
    DBGMCU_FREEZE_TIM15 = DBGMCU_FREEZE_ID(2, DBGMCU_APB2FZ1_DBG_TIM15_Pos),
    DBGMCU_FREEZE_TIM16 = DBGMCU_FREEZE_ID(2, DBGMCU_APB2FZ1_DBG_TIM16_Pos),
    DBGMCU_FREEZE_TIM17 = DBGMCU_FREEZE_ID(2, DBGMCU_APB2FZ1_DBG_TIM17_Pos),
    DBGMCU_FREEZE_HRTIM = DBGMCU_FREEZE_ID(2, DBGMCU_APB2FZ1_DBG_HRTIM_Pos),
    DBGMCU_FREEZE_I2C4_SMBUS = DBGMCU_FREEZE_ID(3, DBGMCU_APB4FZ1_DBG_I2C4_Pos),
    DBGMCU_FREEZE_LPTIM2 = DBGMCU_FREEZE_ID(3, DBGMCU_APB4FZ1_DBG_LPTIM2_Pos),
    DBGMCU_FREEZE_LPTIM3 = DBGMCU_FREEZE_ID(3, DBGMCU_APB4FZ1_DBG_LPTIM3_Pos),
    DBGMCU_FREEZE_LPTIM4 = DBGMCU_FREEZE_ID(3, DBGMCU_APB4FZ1_DBG_LPTIM4_Pos),
    DBGMCU_FREEZE_LPTIM5 = DBGMCU_FREEZE_ID(3, DBGMCU_APB4FZ1_DBG_LPTIM5_Pos),
    DBGMCU_FREEZE_RTC = DBGMCU_FREEZE_ID(3, DBGMCU_APB4FZ1_DBG_RTC_Pos),
    DBGMCU_FREEZE_IWDG1 = DBGMCU_FREEZE_ID(3, DBGMCU_APB4FZ1_DBG_IWDG1_Pos),
    /* Defined for code ported from CMSIS users; always SPL_ERR_UNSUPPORTED (HW-004). */
    DBGMCU_FREEZE_FDCAN = DBGMCU_FREEZE_ID(4, DBGMCU_APB1HFZ1_DBG_FDCAN_Pos)
} DBGMCU_FreezeTypeDef;

/* DBGMCU_CR low-power debug modes (1 = automatic clock stop disabled in that mode). Keep all of
 * them 0 in production builds: power measurements are invalid while they are set. */
#define DBGMCU_LP_SLEEP_D1 DBGMCU_CR_DBG_SLEEPD1
#define DBGMCU_LP_STOP_D1 DBGMCU_CR_DBG_STOPD1
#define DBGMCU_LP_STANDBY_D1 DBGMCU_CR_DBG_STANDBYD1
#define DBGMCU_LP_ALL (DBGMCU_LP_SLEEP_D1 | DBGMCU_LP_STOP_D1 | DBGMCU_LP_STANDBY_D1)

/* DBGMCU_CR debug clock enables. DBGMCU_CLK_TRACE is defined but not supported in v0.2: TRACECLK
 * comes from pll1_r_ck, which the v0.2 RCC never enables (OPEN-DBG-6). */
#define DBGMCU_CLK_D1 DBGMCU_CR_DBG_CKD1EN
#define DBGMCU_CLK_D3 DBGMCU_CR_DBG_CKD3EN
#define DBGMCU_CLK_ALL (DBGMCU_CLK_D1 | DBGMCU_CLK_D3)
#define DBGMCU_CLK_TRACE DBGMCU_CR_DBG_TRACECKEN

/* Raw DBGMCU_IDC: dev_id = bits 11:0 (bits 15:12 reserved, masked), rev_id = bits 31:16.
 * Always SPL_OK for non-NULL pointers; interpretation is in DBGMCU_CheckRevision. */
/* Level: PARAM[F] */
SPL_Status DBGMCU_GetIdCode(uint16_t *dev_id, uint16_t *rev_id);

/* Declared SPL_H7_SILICON_REV against DBGMCU_IDC (rows checked top to bottom):
 *   IDC == 0                                   -> SPL_OK (not readable: declaration is used)
 *   DEV_ID != 0x450                            -> SPL_ERR_UNSUPPORTED (other device)
 *   REV_ID not in {0x2001, 0x2003, 0x2007}     -> SPL_ERR_UNSUPPORTED (silicon not supported)
 *   REV_ID supported but != declaration        -> SPL_ERR_HW (declaration wrong: fix and rebuild)
 *   REV_ID == declaration                      -> SPL_OK */
/* Level: UNSUPPORTED[r] HW[r] */
SPL_Status DBGMCU_CheckRevision(void);

/* Same check; on SPL_OK writes the effective revision (SPL_H7_SILICON_REV). On any other status
 * *rev_id is not written. */
/* Level: PARAM[F] UNSUPPORTED[r] HW[r] */
SPL_Status DBGMCU_GetRevision(uint16_t *rev_id);

/* Level: PARAM[F] HW[r] */
SPL_Status DBGMCU_SetLowPowerDebug(uint32_t modes);
/* Level: PARAM[F] */
SPL_Status DBGMCU_GetLowPowerDebug(uint32_t *modes);

/* DBGMCU_CLK_TRACE in clocks -> SPL_ERR_UNSUPPORTED, nothing written. TRACECLKEN is preserved on
 * write and reported by DBGMCU_GetDebugClocks. */
/* Level: PARAM[F] UNSUPPORTED[r] HW[r] */
SPL_Status DBGMCU_SetDebugClocks(uint32_t clocks);
/* Level: PARAM[F] */
SPL_Status DBGMCU_GetDebugClocks(uint32_t *clocks);

/* Freeze only acts while the core is halted in debug. TIM1/8/15/16/17 outputs are disabled while
 * frozen. ERRATA ES0392 2.18.4 (caller): freezing the RTC does not stop the sub-second alarm
 * comparison; with MASKSS != 0 an alarm flag may be set again during a breakpoint (RTC, v0.5). */
/* Level: PARAM[F] UNSUPPORTED[r] HW[r] */
SPL_Status DBGMCU_SetFreeze(DBGMCU_FreezeTypeDef id, uint8_t freeze);
/* Level: PARAM[F] UNSUPPORTED[r] */
SPL_Status DBGMCU_GetFreeze(DBGMCU_FreezeTypeDef id, uint8_t *frozen);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_DBGMCU_H */
