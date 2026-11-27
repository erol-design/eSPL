#ifndef STM32H7_PWR_H
#define STM32H7_PWR_H
#include <stddef.h>
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

/* Power control: supply configuration and voltage scaling (RM0433 Rev 9 sections 6.4, 6.6.2, 6.8;
 * Docs/v0.2_PWR_CONTRACT.md).
 *
 * Supply configuration (PWR_CR3 lower byte) is written once after POR and only by
 * PWR_ConfigSupply (PLAN section 5 question 1, decision (b)). The ST start-up supply macros must
 * not be used: ExitRun0Mode stays empty. */
#if defined(USE_PWR_LDO_SUPPLY) || defined(USE_PWR_DIRECT_SMPS_SUPPLY) ||                          \
    defined(USE_PWR_EXTERNAL_SOURCE_SUPPLY) || defined(USE_PWR_SMPS_1V8_SUPPLIES_LDO) ||           \
    defined(USE_PWR_SMPS_2V5_SUPPLIES_LDO) || defined(USE_PWR_SMPS_1V8_SUPPLIES_EXT_AND_LDO) ||    \
    defined(USE_PWR_SMPS_2V5_SUPPLIES_EXT_AND_LDO) || defined(USE_PWR_SMPS_1V8_SUPPLIES_EXT) ||    \
    defined(USE_PWR_SMPS_2V5_SUPPLIES_EXT)
#error "USE_PWR_*_SUPPLY must not be defined: the supply is configured by PWR_ConfigSupply only"
#endif

#ifdef __cplusplus
extern "C"
{
#endif

/* LDO: LDOEN = 1, BYPASS = 0. BYPASS: LDOEN = 0, BYPASS = 1 (RM0433 Table 34). H743 has no SMPS. */
typedef enum
{
    PWR_SUPPLY_LDO = 1U,
    PWR_SUPPLY_BYPASS = 2U
} PWR_Supply;

typedef struct
{
    uint32_t locked;        /* 1 = PWR_CR3.SCUEN == 0 (supply already written) */
    PWR_Supply supply;      /* current LDOEN/BYPASS */
    uint32_t act_vos_ready; /* PWR_CSR1.ACTVOSRDY */
} PWR_SupplyStatus;

/* Smaller value = higher core voltage. VOS0 = VOS1 programmed + SYSCFG_PWRCR.ODEN = 1. */
typedef enum
{
    PWR_VOS0 = 0U,
    PWR_VOS1 = 1U,
    PWR_VOS2 = 2U,
    PWR_VOS3 = 3U
} PWR_Vos;

typedef struct
{
    PWR_Vos vos;            /* requested: PWR_D3CR.VOS (+ ODEN) */
    uint32_t vos_ready;     /* PWR_D3CR.VOSRDY */
    PWR_Vos act_vos;        /* PWR_CSR1.ACTVOS (cannot show VOS0) */
    uint32_t act_vos_ready; /* PWR_CSR1.ACTVOSRDY */
} PWR_VosStatus;

/* Single write of the supply configuration followed by the only bounded wait of the library:
 * up to `budget` reads of PWR_CSR1 until ACTVOSRDY = 1 (Run* forbids RAM writes, so the caller
 * cannot poll in C). SCUEN = 0 and the same supply: no write, wait only. SCUEN = 0 and a different
 * supply: SPL_ERR_STATE (power cycle needed). SPL_ERR_TIMEOUT: the write has been done.
 * Call point is OPEN (PWR-A1). */
/* Level: PARAM[F] STATE[F] HW[r] TIMEOUT[r] */
SPL_Status PWR_ConfigSupply(PWR_Supply supply, uint32_t budget);

/* Read only. Do not call while ACTVOSRDY = 0 (writes *st to RAM). */
/* Level: PARAM[F] HW[r] */
SPL_Status PWR_GetSupplyStatus(PWR_SupplyStatus *st);

/* Starts a voltage scaling change; the caller polls PWR_GetVoltageScaling.
 * VOS0 only on REV_ID 0x2001/0x2003, LDO supply, from VOS1, with RCC_APB4ENR.SYSCFGEN = 1
 * (ERRATA ES0392 2.2.21). Lowering: current clocks and FLASH latency must fit the target.
 * Caller duties: TJ <= 105 C and VDDLDO >= 1.7 V in VOS0 (DS12110 Table 113); disable VOS0 before
 * any low-power mode; in bypass, match the external regulator to VOS. ES0392 2.2.23: WWDG is only
 * reliable with VDD >= 2.7 V or VOS2/VOS3. VOSRDY may not fall immediately after the write
 * (PWR-A5): apply the G6-measured delay before raising the clock. STATE (every level): a running
 * HRTIM (HRTIMEN and a TxCEN or OENR bit) while the scale changes (U-3). */
/* Level: PARAM[F] STATE[F,r] UNSUPPORTED[r] HW[r] BUSY[r] */
SPL_Status PWR_StartVoltageScaling(PWR_Vos vos, uint32_t hse_hz);

/* CCL-2 note: ODEN (VOS0) is SYSCFG_PWRCR.ODEN and reads 0 while RCC_APB4ENR.SYSCFGEN = 0, so with
 * the SYSCFG clock off a VOS0 state is reported as VOS1 (the RCC / PWR limit checks then use the
 * stricter 400 MHz limit). A caller that used VOS0 enables the SYSCFG clock first. */
/* Level: PARAM[F] HW[r] */
SPL_Status PWR_GetVoltageScaling(PWR_VosStatus *st);

/* PWR_CR1.DBP (backup domain write access: RCC_BDCR, RTC, backup SRAM). */
/* Level: PARAM[F] */
SPL_Status PWR_SetBackupAccess(uint32_t enable);

/* ---- v0.11: USB supply (Docs/v0.11_USB_CRS_CONTRACT.md, RM0433 6.4 "USB regulator", PWR_CR3 bits 26..24) ----
 * VDD33USB comes either from the internal USB regulator (USBREGEN = 1: VDD33USB is then an OUTPUT) or from an external
 * supply (USBREGEN = 0: VDD33USB and VDD50USB must be tied together). In both cases the VDD33USB level detector
 * (USB33DEN) must be on before the USB transceiver is used, and USB33RDY tells when the supply is valid.
 * NUCLEO-H753ZI: SB13 ON ties VDD33_USB_1 to 3V3_VDD (external supply): use PWR_USB_SUPPLY_EXTERNAL; the regulator would
 * drive an output that is already powered (UM2407, HW-903). */
typedef enum
{
    PWR_USB_SUPPLY_OFF = 0U,       /* USBREGEN = 0, USB33DEN = 0 (reset state) */
    PWR_USB_SUPPLY_EXTERNAL = 1U,  /* USBREGEN = 0, USB33DEN = 1 */
    PWR_USB_SUPPLY_REGULATOR = 2U  /* USBREGEN = 1, USB33DEN = 1 */
} PWR_UsbSupply;

typedef struct
{
    PWR_UsbSupply supply; /* from USBREGEN / USB33DEN */
    uint32_t ready;       /* PWR_CR3.USB33RDY (meaningful with USB33DEN = 1) */
} PWR_UsbSupplyStatus;

/* One 32-bit PWR_CR3 store: USBREGEN and USB33DEN together (the RM gives no order), the supply byte (LDOEN / BYPASS) written back
 * as read and SCUEN written 0. STATE: SCUEN = 1 (supply not configured yet: that store would spend the single write of the
 * supply byte; call PWR_ConfigSupply first); SCUEN clears only by that write, so it is a software state: SPL_REQUIRE as in
 * PWR_StartVoltageScaling. STATE (every level, plain return: a hardware-dependent state): a different supply while an OTG core
 * runs (bus clock on and OTG_GCCFG.PWRDWN = 1, as RCC_SetUsbKernelSource); the same supply is rewritten. HW: the read-back
 * differs. Caller: with a board that ties VDD33USB to a supply use EXTERNAL. Why no byte / half-word store of the upper bytes (RM0433 6.8.1 allows them, 6.8.4 says
 * the upper bytes have no limit): how the write-once logic reacts to a byte store is not in the RM; the word store after
 * PWR_ConfigSupply is the conservative choice (contract D-3). */
/* Level: PARAM[F] STATE[F,r] HW[r] */
SPL_Status PWR_SetUsbSupply(PWR_UsbSupply supply);

/* Read only. HW: USBREGEN = 1 with USB33DEN = 0 (the regulator without its detector is not a mode of PWR_SetUsbSupply; a legal
 * register state written outside the SPL): *st is filled (supply = REGULATOR, ready as read) and the status says the combination
 * is not a driver mode. */
/* Level: PARAM[F] HW[r] */
SPL_Status PWR_GetUsbSupply(PWR_UsbSupplyStatus *st);

/* SPL_OK: USB33DEN = 1 and USB33RDY = 1. SPL_BUSY: USB33DEN = 1 and USB33RDY = 0 (give the wait a time limit). SPL_ERR_STATE:
 * USB33DEN = 0 (USB33RDY is not defined without the detector). */
/* Level: STATE[r] BUSY[r] */
SPL_Status PWR_UsbSupplyReady(void);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_PWR_H */
