#ifndef STM32H7_CRS_H
#define STM32H7_CRS_H
/* CRS driver, v0.11 (Docs/v0.11_USB_CRS_CONTRACT.md): clock recovery system, trimming of HSI48 against a SYNC signal
 * (USB SOF, LSE). One instance (no instance argument). RM0433 Rev 9 section 9. Ported from the G4 module
 * (eSPL/G4/Inc/stm32g4_crs.h); the differences are the TRIM width (6 bits), the SYNCSRC encoding and the missing SKU guard.
 *
 * Caller duties (not checked by the driver):
 *  - Clock: RCC_EnablePeriphClock(RCC_PERIPH_CRS) (RCC_APB1HENR.CRSEN); HSI48 started and ready (RCC_StartOsc(RCC_OSC_HSI48)).
 *    With the bus clock off every write is lost and the API still answers SPL_OK.
 *  - SYNC source running: USB SOF of the selected OTG instance (that OTG core enabled, connected and enumerated: the SOF exists
 *    only on a live bus) or LSE on. No register shows a missing SYNC source (CRS_TrySyncOk stays SPL_WOULD_BLOCK): bound the poll.
 *  - Errata ES0392 2.2.3: with the USB SOF as SYNC source the CRS does not work on silicon revisions Y and W (ES0392 Table 3
 *    column "Rev. Y,W"; the workaround is LSE as SYNC source). This library supports only revisions X, V and T
 *    (SPL_H7_SILICON_REV, stm32h7_dbgmcu.h), where the item does not apply (column "-"): no guard in the driver. A caller that
 *    ports the code to a Y / W part must use CRS_SYNCSRC_LSE.
 *  - Concurrency: serialize callers (task vs ISR); the CR writers are read-modify-write.
 * Common rules: no function waits; no static state; no clock is enabled here. CR writes never copy SWSYNC back (self-clearing
 * command, RM0433 9.7.1). Status codes (METHOD 1.12): PARAM and the STATE answers on software bits (CEN, AUTOTRIMEN) are
 * SPL_REQUIRE (FULL only); the answers that report hardware state (SWSYNC pending, the ISR flags) are plain returns. The helper
 * checks of CRS_CalcReload / CRS_CalcErrorLimit on the frequency arguments (sync_hz = 0, target_hz < sync_hz, results out of range)
 * are plain returns (division by zero and range results), the pointer and step checks are SPL_REQUIRE (Level tags).
 * HSI48 stays on while the CRS is enabled: RCC_StopOsc(RCC_OSC_HSI48) is not refused for the CRS, the USB kernel clock or the RNG
 * (RCC_StopOsc note); an uncalibrated HSI48 is -4.5 / +3.5 % (DS12110 Table 36), too far for USB full speed: lock the CRS before
 * the host enumerates. CRS_CFGR resets to SYNCSRC = USB1 SOF (code 2): CRS_Config is mandatory. Stop freezes the CRS, Standby powers it
 * down (RM0433 Table 88). */
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* CRS_InitTypeDef.sync_source: CFGR.SYNCSRC codes. They follow RM0433 Table 92 (peripheral interconnect matrix: lse_ck -> crs_sync1,
 * USB1 SOF -> crs_sync2, USB2 SOF -> crs_sync3), NOT Table 87 of the CRS chapter, which lists USB2 SOF on crs_sync_in_0 and code 3 as
 * reserved: measured on the card (rev V, HW-918) code 3 receives the OTG_HS2 SOF and code 0 receives nothing. The reset value
 * 0x2022 BB7F selects code 2 (USB1 SOF). */
#define CRS_SYNCSRC_LSE 1U      /* crs_sync1: LSE */
#define CRS_SYNCSRC_USB1_SOF 2U /* crs_sync2: OTG_HS1 (reset value) */
#define CRS_SYNCSRC_USB2_SOF 3U /* crs_sync3: OTG_HS2 (aliased OTG_FS, the FS-only instance on CN13 of NUCLEO-H753ZI; measured) */
/* Code 0 is rejected (PARAM): Table 92 names no source for it and no SYNC arrived on it on the card. */

/* Reset-value configuration: 48 MHz target, 1 kHz SOF (RM0433 9.4.6). TRIM is 6 bits on H7 (Table 85), reset value 32.
 * CRS_FELIM_DEFAULT is only the RM reset value (it assumes a 0.14 % trim step). The HSI48 user trimming step of DS12110 Rev 11 is
 * 0.175 % (Table 133, rev V; 0.17 % in Table 36, rev Y): CRS_HSI48_STEP_MILLI_PCT with CRS_CalcErrorLimit gives FELIM 42 for a 1 kHz
 * SYNC (48000 ticks), the value to use with the USB SOF. */
#define CRS_RELOAD_DEFAULT 47999U
#define CRS_FELIM_DEFAULT 34U
#define CRS_HSI48_STEP_MILLI_PCT 175U /* 0.175 % in 0.001 % units, DS12110 Rev 11 Table 133 */
#define CRS_TRIM_DEFAULT 32U
#define CRS_TRIM_MAX 63U

/* CR interrupt-enable bits accepted by CRS_InterruptConfig. */
#define CRS_IT_ALL (CRS_CR_SYNCOKIE | CRS_CR_SYNCWARNIE | CRS_CR_ERRIE | CRS_CR_ESYNCIE)
/* ICR clear bits accepted by CRS_ClearFlags. ERRC clears SYNCERR, SYNCMISS, TRIMOVF and with them ERRF (RM0433 9.7.4). */
#define CRS_CLEAR_ALL (CRS_ICR_SYNCOKC | CRS_ICR_SYNCWARNC | CRS_ICR_ERRC | CRS_ICR_ESYNCC)
/* ISR error bits: CRS_GetStatus / CRS_TrySyncOk return SPL_ERR_HW if any is set. */
#define CRS_ERRORS_ALL (CRS_ISR_ERRF | CRS_ISR_SYNCERR | CRS_ISR_SYNCMISS | CRS_ISR_TRIMOVF)
/* ISR flag bits copied into CRS_StatusTypeDef.flags. */
#define CRS_FLAGS_ALL (CRS_ISR_SYNCOKF | CRS_ISR_SYNCWARNF | CRS_ISR_ESYNCF | CRS_ERRORS_ALL)

    typedef struct
    {
        uint32_t sync_source;   /* CRS_SYNCSRC_x (SYNCSRC). */
        uint32_t sync_divider;  /* 0..7 (SYNCDIV): /1, /2, .. /128. */
        uint32_t sync_polarity; /* 0: rising edge, 1: falling edge (SYNCPOL). */
        uint32_t reload;        /* 0..0xFFFF (RELOAD), > 128 * error_limit. */
        uint32_t error_limit;   /* 1..255 (FELIM). */
        uint32_t trim;          /* 0..63 initial TRIM. */
        uint32_t auto_trim;     /* 0/1 (AUTOTRIMEN). */
    } CRS_InitTypeDef;

    typedef struct
    {
        uint32_t flags; /* CRS_ISR & CRS_FLAGS_ALL. */
        uint32_t fecap; /* FECAP: counter value at the last SYNC. */
        uint32_t fedir; /* FEDIR: 1 = HSI48 below target, 0 = above. */
        uint32_t trim;  /* CR.TRIM at the time of the call. */
    } CRS_StatusTypeDef;

    /* RELOAD = (target_hz / sync_hz) - 1 (RM0433 9.4.6, integer division). sync_hz is the SYNC frequency AFTER the SYNCDIV
     * divider. PARAM: NULL, sync_hz = 0, target_hz < sync_hz, result > 0xFFFF. No register access. */
    /* Caller: pass the SYNC frequency after the SYNCDIV divider. */
    /* Level: PARAM[F,r] */
    SPL_Status CRS_CalcReload(uint32_t target_hz, uint32_t sync_hz, uint32_t *reload);
    /* FELIM = (target_hz / sync_hz) * STEP[%] / 100 % / 2, rounded up (RM0433 9.4.6), computed from the exact ratio (not the
     * integer quotient). step_milli_pct = HSI48 trim step in 0.001 % units from the datasheet (CRS_HSI48_STEP_MILLI_PCT = 175 =
     * 0.175 %; 140 = 0.14 %, the step the reset value assumes). PARAM: NULL, sync_hz = 0, target_hz < sync_hz, step 0 or > 100000,
     * result > 255. No register access. */
    /* Caller: pass the SYNC frequency after SYNCDIV and the HSI48 trim step of DS12110 (the value is not checked against the part). */
    /* Level: PARAM[F,r] */
    SPL_Status CRS_CalcErrorLimit(uint32_t target_hz, uint32_t sync_hz, uint32_t step_milli_pct, uint32_t *error_limit);
    /* Writes the whole CFGR (reserved bits 0) and CR.TRIM / CR.AUTOTRIMEN; CR interrupt enables kept. STATE: CEN = 1 (CFGR is
     * write-protected, RM0433 9.7.2). PARAM: NULL, field out of range (sync_source 0 and above 3), reload <= 128 * error_limit
     * (RM0433 9.4.6). */
    /* Caller: none beyond the file-header duties. */
    /* Level: PARAM[F] STATE[F] */
    SPL_Status CRS_Config(const CRS_InitTypeDef *init);
    /* CEN = 1 / CEN = 0 (frequency error counter). Other CR bits kept. */
    /* Caller: CRS_Config first (CFGR is write-protected once CEN = 1); the SYNC source must already be running. */
    /* Level: - */
    SPL_Status CRS_Enable(void);
    /* Caller: none beyond the file-header duties. */
    /* Level: - */
    SPL_Status CRS_Disable(void);
    /* Sets SWSYNC once (software SYNC event). STATE: CEN = 0. BUSY: the previous SWSYNC has not self-cleared yet. */
    /* Caller: none beyond the file-header duties. */
    /* Level: STATE[F] BUSY[r] */
    SPL_Status CRS_GenerateSwSync(void);
    /* enable = 1: AUTOTRIMEN = 1 (TRIM read-only, hardware-controlled); enable = 0: manual trimming. Allowed with CEN = 0 or 1. */
    /* Caller: none beyond the file-header duties. */
    /* Level: PARAM[F] */
    SPL_Status CRS_SetAutoTrim(uint8_t enable);
    /* CR.TRIM = trim (0..63). STATE: AUTOTRIMEN = 1 (TRIM is read-only, RM0433 9.7.1). */
    /* Caller: none beyond the file-header duties. */
    /* Level: PARAM[F] STATE[F] */
    SPL_Status CRS_SetTrim(uint32_t trim);
    /* Caller: none beyond the file-header duties. */
    /* Level: PARAM[F] */
    SPL_Status CRS_GetTrim(uint32_t *trim);
    /* Sets (enable = 1) or clears (enable = 0) the CR bits in mask (non-zero subset of CRS_IT_ALL). One CRS interrupt line
     * (CRS_IRQn). */
    /* Caller: NVIC priority / enable of CRS_IRQn and its handler (the handler clears the flags it handled with CRS_ClearFlags);
     * clear stale flags before enabling. */
    /* Level: PARAM[F] */
    SPL_Status CRS_InterruptConfig(uint32_t mask, uint8_t enable);
    /* Writes ICR = flags (non-zero subset of CRS_CLEAR_ALL). W1C: one plain write, no read-modify-write, then one ISR read-back. */
    /* Caller: none beyond the file-header duties. */
    /* Level: PARAM[F] */
    SPL_Status CRS_ClearFlags(uint32_t flags);
    /* One ISR read (+ CR for trim). SPL_OK, or SPL_ERR_HW when a CRS_ERRORS_ALL bit is set (status filled in both cases; clear
     * with CRS_ICR_ERRC). */
    /* Caller: none beyond the file-header duties. */
    /* Level: PARAM[F] HW[r] */
    SPL_Status CRS_GetStatus(CRS_StatusTypeDef *status);
    /* Poll for a SYNC result. SPL_OK: SYNCOKF = 1 and no error; SPL_ERR_HW: error bit set; SPL_WOULD_BLOCK: CEN = 1 and no
     * SYNCOKF yet (SYNCWARNF alone = still converging); SPL_ERR_STATE: CEN = 0 (counter stopped, no SYNC will ever be evaluated:
     * a software bit, SPL_REQUIRE as the other CEN rules; at FAST a poll with CEN = 0 answers SPL_WOULD_BLOCK). *status is filled
     * on SPL_OK, SPL_ERR_HW and SPL_WOULD_BLOCK only (not on PARAM, not on STATE). */
    /* Caller: the flags are sticky: clear SYNCOKC / SYNCWARNC first for a fresh result; bound the poll (a missing SYNC source
     * is not visible in any register). */
    /* Level: PARAM[F] STATE[F] HW[r] WOULD_BLOCK[r] */
    SPL_Status CRS_TrySyncOk(CRS_StatusTypeDef *status);

#ifdef __cplusplus
}
#endif
#endif
