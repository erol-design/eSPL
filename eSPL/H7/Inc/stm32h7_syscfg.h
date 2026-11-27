#ifndef STM32H7_SYSCFG_H
#define STM32H7_SYSCFG_H
#include <stddef.h>
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

/* System configuration controller (RM0433 Rev 9 section 12, Docs/v0.2_SYSCFG_CONTRACT.md).
 *
 * Every API returns SPL_ERR_STATE while RCC_APB4ENR.SYSCFGEN = 0 (enabling and reading the clock
 * back is the caller's job, METHOD 1.7). Revision-dependent APIs (SYSCFG_LockBreakSources,
 * SYSCFG_SetAnalogSwitchSupply(VDD)) call DBGMCU_CheckRevision() first and forward a non-OK status
 * unchanged (SPL_ERR_UNSUPPORTED or SPL_ERR_HW). SYSCFG_PWRCR (VOS0 overdrive) belongs to PWR and
 * EPIS (Ethernet) is out of scope: both are never written. UR registers are read only. */

#ifdef __cplusplus
extern "C"
{
#endif

/* SYSCFG_PKGR.PKG codes (RM0433 12.3.11); any other code means "all pads enabled". */
#define SYSCFG_PKG_LQFP100 0x0U
#define SYSCFG_PKG_LQFP144 0x2U /* "TQFP144" in RM0433, LQFP144 in DS12110 (OPEN-GPIO-1) */
#define SYSCFG_PKG_176 0x5U     /* TQFP176/UFBGA176 */
#define SYSCFG_PKG_208_240 0x8U /* LQFP208/TFBGA240 */

/* Analog switches Pxy - Pxy_C (SYSCFG_PMCR PxySO: 1 = open, two separate pads).
 * ERRATA ES0392 2.2.26 (documentation): with the switch closed the Pxy_C pin current is limited
 * to 1 mA. On LQFP144 PC2/PC3 have no own pad: opening PC2SO/PC3SO detaches PC2/PC3 from the
 * PC2_C/PC3_C pins (GPIO_Init then returns SPL_ERR_STATE for digital modes). Configure once at
 * start-up and keep static (interpretation of RM0433 Figure 75 note 1). */
#define SYSCFG_ASW_PA0 SYSCFG_PMCR_PA0SO
#define SYSCFG_ASW_PA1 SYSCFG_PMCR_PA1SO
#define SYSCFG_ASW_PC2 SYSCFG_PMCR_PC2SO
#define SYSCFG_ASW_PC3 SYSCFG_PMCR_PC3SO
#define SYSCFG_ASW_ALL (SYSCFG_ASW_PA0 | SYSCFG_ASW_PA1 | SYSCFG_ASW_PC2 | SYSCFG_ASW_PC3)

/* Analog switch supply (PMCR BOOSTE, BOOSTVDDSEL). After enabling the booster wait
 * tSU(BOOST) <= 50 us (DS12110 Table 185) before relying on the switch AC performance: no flag,
 * the wait is the caller's. */
#define SYSCFG_ASW_SUPPLY_VDDA 0U
#define SYSCFG_ASW_SUPPLY_VDDA_BOOST 1U
#define SYSCFG_ASW_SUPPLY_VDD 2U /* BOOSTVDDSEL: revision X and higher */

#define SYSCFG_FMP_ALL                                                                             \
    (SYSCFG_PMCR_I2C1_FMP | SYSCFG_PMCR_I2C2_FMP | SYSCFG_PMCR_I2C3_FMP | SYSCFG_PMCR_I2C4_FMP |   \
     SYSCFG_PMCR_I2C_PB6_FMP | SYSCFG_PMCR_I2C_PB7_FMP | SYSCFG_PMCR_I2C_PB8_FMP |                 \
     SYSCFG_PMCR_I2C_PB9_FMP)

/* Compensation cell code source (CCCSR.CS). The cell needs the CSI clock (RM0433 11.3.11) and
 * works in two supply ranges: 1.62..2.0 V and 2.7..3.6 V (caller duty). */
#define SYSCFG_COMP_CODE_CELL 0U
#define SYSCFG_COMP_CODE_REGISTER 1U

/* Break sources (SYSCFG_CFGR, set-only until system reset). PVDL also locks PWR_CR1.PVDE/PLS:
 * configure the PVD first. */
#define SYSCFG_BRK_ALL                                                                             \
    (SYSCFG_CFGR_AXISRAML | SYSCFG_CFGR_ITCML | SYSCFG_CFGR_DTCML | SYSCFG_CFGR_SRAM1L |           \
     SYSCFG_CFGR_SRAM2L | SYSCFG_CFGR_SRAM3L | SYSCFG_CFGR_SRAM4L | SYSCFG_CFGR_BKRAML |           \
     SYSCFG_CFGR_CM7L | SYSCFG_CFGR_FLASHL | SYSCFG_CFGR_PVDL)

#define SYSCFG_HSLV_VDD_MIN_MV 1620U
#define SYSCFG_HSLV_VDD_MAX_MV 2700U

/* *pkg = PKGR.PKG[3:0]; SPL_OK for every code (package decisions are made by GPIO). */
/* Level: PARAM[F] STATE[F] */
SPL_Status SYSCFG_GetPackage(uint32_t *pkg);

/* Level: PARAM[F] STATE[F] */
SPL_Status SYSCFG_SetAnalogSwitch(uint32_t switches, uint8_t open);
/* Level: PARAM[F] STATE[F] */
SPL_Status SYSCFG_GetAnalogSwitch(uint32_t *open_switches);
/* Level: PARAM[r] STATE[F] */
SPL_Status SYSCFG_SetAnalogSwitchSupply(uint32_t supply);
/* Level: PARAM[F] STATE[F] */
SPL_Status SYSCFG_SetFastModePlus(uint32_t mask, uint8_t enable);

/* EXTI line 0..15 -> port (EXTICR). The line must be masked in EXTI (CPUIMR1, CPUEMR1, D3PMR1),
 * else SPL_ERR_STATE. Pin not in package or PK8..PK15: SPL_ERR_PARAM. The pin must not be in
 * analog mode (RM0433 11.3.8, caller). *port_index: 0 = GPIOA .. 10 = GPIOK. */
/* Level: PARAM[F] STATE[F] */
SPL_Status SYSCFG_SetExtiSource(uint32_t line, GPIO_TypeDef *port);
/* Level: PARAM[F] STATE[F] HW[r] */
SPL_Status SYSCFG_GetExtiSource(uint32_t line, uint32_t *port_index);

/* Level: PARAM[F] STATE[F] */
SPL_Status SYSCFG_EnableCompensationCell(uint32_t code_source);
/* Level: STATE[F] */
SPL_Status SYSCFG_DisableCompensationCell(void);
/* SPL_OK ready; SPL_BUSY enabled, CSI on, not ready yet (caller-owned polling bound, time not given
 * by RM/DS: OPEN-SYS-8); SPL_ERR_STATE cell disabled or CSI off (waiting cannot help). */
/* Level: STATE[F] BUSY[r] */
SPL_Status SYSCFG_GetCompensationStatus(void);
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status SYSCFG_GetCompensationValue(uint8_t *pmos, uint8_t *nmos);
/* Level: PARAM[F] STATE[F] */
SPL_Status SYSCFG_SetCompensationCode(uint8_t pmos, uint8_t nmos);

/* HSLV: setting it with VDD above 2.7 V might be destructive (RM0433 12.3.7). vdd_mv is the
 * highest VDD the caller guarantees; enable = 1 needs 1620 <= vdd_mv <= 2700 and the IO_HSLV
 * option bit (UR17). The library cannot measure VDD. */
/* Level: PARAM[F] STATE[F] */
SPL_Status SYSCFG_SetIoHighSpeedLowVoltage(uint8_t enable, uint32_t vdd_mv);

/* Set-only until system reset; read back, missing bits -> SPL_ERR_HW. */
/* Level: PARAM[F] STATE[F] HW[r] */
SPL_Status SYSCFG_LockBreakSources(uint32_t sources);
/* Level: PARAM[F] STATE[F] */
SPL_Status SYSCFG_GetBreakSources(uint32_t *sources);

/* Raw URn (index 0, 2..17); index 1 SPL_ERR_UNSUPPORTED (UR1 absent, HW-004). Never written. */
/* Level: PARAM[F] STATE[F] UNSUPPORTED[F] */
SPL_Status SYSCFG_ReadUserRegister(uint32_t index, uint32_t *value);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_SYSCFG_H */
