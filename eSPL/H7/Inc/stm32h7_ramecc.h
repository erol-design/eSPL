#ifndef STM32H7_RAMECC_H
#define STM32H7_RAMECC_H
#include <stddef.h>
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

/* RAM ECC monitoring unit RAMECC (RM0433 Rev 9 section 3, Docs/v0.4B_RNG_RAMECC_CONTRACT.md). Three
 * units (RAMECC1 in D1, RAMECC2 in D2, RAMECC3 in D3) with 12 monitors, one per RAM. The RAM ECC
 * controllers are always on (RM0433 3.3.1): this module only reads the diagnostic registers and
 * sets interrupt enables; it cannot switch ECC on or off, it does not correct, scrub or write
 * back data, it configures no NVIC, NMI, BusFault or timer break path (SYSCFG_LockBreakSources is
 * the SYSCFG module's). Flash ECC (FLASH_GetEccStatus) and the L1 cache ECC are other mechanisms.
 * No static state, no waits. Registers are accessed with 32 bit single accesses only (RM0433 3.4).
 *
 * Monitors are named by memory (RAMECC_Monitor); the unit and the monitor register block are
 * internal (Private/stm32h7_ramecc_map.h). Constant prefixes are separate on purpose because the
 * bit positions differ: RAMECC_UNIT_IRQ_* (RAMECC_IER, bit 0..3), RAMECC_MON_IRQ_* (RAMECC_MxCR
 * interrupt enables, written shifted by 2) and RAMECC_FLAG_* (RAMECC_MxSR flags). The masks
 * overlap, so a constant of one set given to an API of another set is NOT caught by the PARAM
 * checks: pass each API only its own prefix.
 *
 * Check classes (METHOD 1.11): argument checks are validations (SPL_REQUIRE, FULL only); the
 * D2 clock ready flag (BUSY) and the hardware error flags (GetStatus SPL_ERR_HW) are plain returns
 * at every level.
 *
 * Caller duties: RAMECC has no RCC enable bit. D2 monitors (RAMECC2) answer BUSY until
 * RCC_CR.D2CKRDY = 1; D2 has a clock only while at least one D2 peripheral / SRAM is allocated
 * (RM0433 8.5.9), otherwise the BUSY lasts for ever: bound the retries. After a D2 DStandby exit
 * wait SBF_D2 = 0 too (RM0433 6.7.9; not checked here) and configure RAMECC2 again. Initialise the
 * RAM you own and whose content is not retained (full words; AXI SRAM and ITCM 64 bit aligned)
 * BEFORE the interrupts are enabled; never fill backup SRAM or retained SRAM4 (RM0433 2.4); reading
 * a never written word can raise an ECC error. Clear stale flags (RAMECC_MonitorClearFlags) before
 * RAMECC_MonitorInit enables interrupts. Context latching (ECCELEN) must be on BEFORE an error
 * happens. A double error is a loss of data integrity: the RM does not say what the core sees
 * (BusFault, NMI or wrong data: HW-083), the corrupted data may already have been used. Single
 * error interrupts (ECCSEIE) are off by default: the RM does not say whether corrected data is
 * written back, one stuck bit may raise a single error on every read (HW-079). Backup SRAM: keep
 * RCC_AHB4ENR.BKPRAMEN = 1 (ES0392 2.2.24) and PWR_CR1.DBP for writes. The three units share one
 * NVIC line (ECC_IRQn = 145): the handler scans all monitors (RAMECC_GetErrorMonitors).
 *
 * Provisional user decisions (contract UD-5..UD-8, not yet decided): UD-5 memory named monitor
 * enum with the ETM RAM monitor; UD-6 RAMECC_MonitorGetStatus returns SPL_ERR_HW for a double
 * error flag and still fills the output; UD-7 the D2 clock ready flag is a result check (BUSY);
 * UD-8 no scrub / RAM initialisation helper. */

#ifdef __cplusplus
extern "C"
{
#endif

typedef enum
{
    RAMECC_UNIT_D1 = 0U, /* RAMECC1, 5 monitors */
    RAMECC_UNIT_D2 = 1U, /* RAMECC2, 5 monitors (D2 clock: BUSY until D2CKRDY) */
    RAMECC_UNIT_D3 = 2U  /* RAMECC3, 2 monitors */
} RAMECC_Unit;

#define RAMECC_UNIT_COUNT 3U
#define RAMECC_MONITOR_COUNT 12U

/* The value is the monitor index n (bit n of the GetErrorMonitors masks). Widths: AXI SRAM and ITCM
 * hold 64 bit words, the others 32 bit words (RM0433 3.2; the width of the ETM RAM is not given: it
 * is treated as 32 bit, HW-082). The monitor to RAM section mapping (SRAM1_0 / _1, D0TCM / D1TCM,
 * ETM RAM role) is not given by the RM either (HW-082). */
typedef enum
{
    RAMECC_MON_AXISRAM = 0U, /* RAMECC1 monitor 1, AXI SRAM 512 KB, 64 bit */
    RAMECC_MON_ITCM = 1U,    /* RAMECC1 monitor 2, ITCM-RAM 64 KB, 64 bit */
    RAMECC_MON_DTCM0 = 2U,   /* RAMECC1 monitor 3, DTCM-RAM D0TCM 64 KB */
    RAMECC_MON_DTCM1 = 3U,   /* RAMECC1 monitor 4, DTCM-RAM D1TCM 64 KB */
    RAMECC_MON_ETM = 4U,     /* RAMECC1 monitor 5, ETM RAM 4 KB */
    RAMECC_MON_SRAM1_0 = 5U, /* RAMECC2 monitor 1, SRAM1_0 64 KB */
    RAMECC_MON_SRAM1_1 = 6U, /* RAMECC2 monitor 2, SRAM1_1 64 KB */
    RAMECC_MON_SRAM2_0 = 7U, /* RAMECC2 monitor 3, SRAM2_0 64 KB */
    RAMECC_MON_SRAM2_1 = 8U, /* RAMECC2 monitor 4, SRAM2_1 64 KB */
    RAMECC_MON_SRAM3 = 9U,   /* RAMECC2 monitor 5, SRAM3 32 KB */
    RAMECC_MON_SRAM4 = 10U,  /* RAMECC3 monitor 1, SRAM4 64 KB */
    RAMECC_MON_BKPRAM = 11U  /* RAMECC3 monitor 2, backup SRAM 4 KB */
} RAMECC_Monitor;

/* RAMECC_IER bits (unit level, RAMECC_UnitInterruptConfig). The combination logic of GIE and the
 * global enables is not given by the RM (HW-074): the bits are written as given. */
#define RAMECC_UNIT_IRQ_GIE 0x1U       /* GIE */
#define RAMECC_UNIT_IRQ_SINGLE 0x2U    /* GECCSEIE */
#define RAMECC_UNIT_IRQ_DOUBLE 0x4U    /* GECCDEIE */
#define RAMECC_UNIT_IRQ_DOUBLE_BW 0x8U /* GECCDEBWIE */
#define RAMECC_UNIT_IRQ_ALL 0xFU

/* Monitor interrupt enables (RAMECC_MonitorInit irq_mask; written to RAMECC_MxCR bits 2..4). */
#define RAMECC_MON_IRQ_SINGLE 0x1U    /* ECCSEIE */
#define RAMECC_MON_IRQ_DOUBLE 0x2U    /* ECCDEIE */
#define RAMECC_MON_IRQ_DOUBLE_BW 0x4U /* ECCDEBWIE */
#define RAMECC_MON_IRQ_ALL 0x7U

/* Monitor status flags (RAMECC_MxSR; RM0433 says rc_w0, the silicon is plain read / write: HW-075).
 */
#define RAMECC_FLAG_SINGLE 0x1U    /* SEDCF: single error detected and corrected */
#define RAMECC_FLAG_DOUBLE 0x2U    /* DEDF: double error detected */
#define RAMECC_FLAG_DOUBLE_BW 0x4U /* DEBWDF: double error on a byte write */
#define RAMECC_FLAG_ALL 0x7U

typedef struct
{
    uint32_t irq_mask; /* RAMECC_MON_IRQ_*; ECCSEIE is off by default (single error storm risk) */
    uint8_t latch;     /* 1: ECCELEN, latch address / data / ECC code of a read error; 0 / 1 */
    uint8_t reserved[3];
} RAMECC_MonitorInitTypeDef;

typedef struct
{
    uint32_t flags;        /* RAMECC_FLAG_* (SR & 7) */
    uint32_t irq_mask;     /* RAMECC_MON_IRQ_* (CR bits 2..4 shifted back) */
    uint8_t latch_enabled; /* ECCELEN */
    uint8_t reserved[3];
} RAMECC_MonitorStatus;

/* Error context in the fixed read order SR, CR, FAR, FDRL, [FDRH], FECR, SR. The context is only
 * meaningful when flags_before != 0 (zero is the reset value: fadd = 0 is not "address 0"); with
 * latch_enabled = 0 the context may be stale or invalid; flags_before != flags_after means a new
 * error kind was flagged during the read (the context may be torn). A second error of the same kind
 * is not visible and whether it overwrites the context is not given by the RM (HW-076): there is no
 * counter and no "every error captured with a complete context" claim. fadd is the raw FAR (full
 * bus address or RAM offset: not given, HW-076). Byte write double errors (DEBWDF): whether the
 * context is latched is not given (the RM names read errors only). */
typedef struct
{
    uint32_t flags_before; /* SR before the context was read */
    uint32_t flags_after;  /* SR after the context was read */
    uint32_t fadd;         /* MxFAR */
    uint32_t fdatal;       /* MxFDRL */
    uint32_t fdatah;       /* MxFDRH, 0 when has_fdatah = 0 */
    uint32_t fec;          /* MxFECR */
    uint8_t latch_enabled; /* CR.ECCELEN when the context was read */
    uint8_t has_fdatah;    /* 1 for the 64 bit monitors (AXI SRAM, ITCM) */
    uint8_t reserved[2];
} RAMECC_ErrorRecord;

/* ECC-1: IER = mask (one 32 bit store). PARAM: unit out of range; mask with a bit outside
 * RAMECC_UNIT_IRQ_ALL. BUSY: unit D2 while RCC_CR.D2CKRDY = 0 (every level, nothing written). A
 * stale flag with an interrupt enable raises the interrupt at once. Caller: NVIC ECC_IRQn. */
/* Level: PARAM[F] BUSY[r] */
SPL_Status RAMECC_UnitInterruptConfig(RAMECC_Unit unit, uint32_t mask);
/* ECC-2: MxCR = (irq_mask << 2U) | ECCELEN (one store; reserved bits 0; the unit is not "enabled",
 * RAM ECC is always on). PARAM: mon >= 12; NULL init; irq_mask with a bit outside
 * RAMECC_MON_IRQ_ALL; latch > 1. BUSY: D2 monitor while D2CKRDY = 0 (every level, nothing
 * written). Context is latched only while ECCELEN = 1 at the time of the error. A stale flag with
 * an interrupt enable raises the interrupt at once: RAMECC_MonitorClearFlags first. Read side
 * effect: none. */
/* Level: PARAM[F] BUSY[r] */
SPL_Status RAMECC_MonitorInit(RAMECC_Monitor mon, const RAMECC_MonitorInitTypeDef *init);
/* ECC-3: MxCR = 0 (interrupt enables and ELEN off). Flags are NOT cleared and FAR / FDRL / FDRH /
 * FECR are not changed. PARAM: mon >= 12. BUSY: D2 monitor while D2CKRDY = 0 (nothing written). */
/* Level: PARAM[F] BUSY[r] */
SPL_Status RAMECC_MonitorDeInit(RAMECC_Monitor mon);
/* ECC-4: *st = flags (SR & 7, read once), irq_mask and latch_enabled (CR, read once). Flags are
 * not cleared. SPL_ERR_HW (every level, provisional UD-6): DEDF or DEBWDF set, a double error is a
 * loss of data integrity; *st is filled anyway (output exception of METHOD 1.8): read *st on
 * SPL_ERR_HW too. A single corrected error (SEDCF) alone is SPL_OK. PARAM: mon >= 12; NULL st.
 * BUSY: D2 monitor while D2CKRDY = 0 (output unchanged). Recovery: handle the data loss, then
 * RAMECC_MonitorClearFlags with the flags read. */
/* Level: PARAM[F] HW[r] BUSY[r] */
SPL_Status RAMECC_MonitorGetStatus(RAMECC_Monitor mon, RAMECC_MonitorStatus *st);
/* ECC-5: reads the error context in the fixed order SR, CR, FAR, FDRL, [FDRH, 64 bit monitors
 * only], FECR, SR. No write. MxFDRH of a 32 bit monitor is reserved and never read (has_fdatah = 0,
 * fdatah = 0). Always SPL_OK after the checks: the hazards (no flag, no latch, torn context,
 * address format) are reported in the record, see RAMECC_ErrorRecord. PARAM: mon >= 12; NULL rec.
 * BUSY: D2 monitor while D2CKRDY = 0 (record unchanged). Call from one context per monitor (not an
 * ISR against the main loop). */
/* Level: PARAM[F] BUSY[r] */
SPL_Status RAMECC_MonitorGetErrorRecord(RAMECC_Monitor mon, RAMECC_ErrorRecord *rec);
/* ECC-6: sr = SR (read), SR = sr & ~flags (reserved 0), then SR is read back (METHOD 1.7). The
 * selected flags are cleared and the others keep the value read. RM0433 3.4.3 calls the flags rc_w0
 * but the silicon is plain read / write (measured NUCLEO-H753ZI 2026-11-18: HW-075), so a store of
 * ones would SET flags: the store is never ~flags. A flag set by hardware between the read and the
 * store is lost, and so is a second error of the same kind between the status read and the clear:
 * clear only the flags read in this interrupt turn (HW-075); whether the context registers are
 * cleared is not given (HW-076). PARAM: mon >= 12; flags 0 (a silent no-op is refused); flags
 * outside RAMECC_FLAG_ALL. BUSY: D2 monitor while D2CKRDY = 0 (nothing written). */
/* Level: PARAM[F] BUSY[r] */
SPL_Status RAMECC_MonitorClearFlags(RAMECC_Monitor mon, uint32_t flags);
/* ECC-7: interrupt handler entry. *mask bit n (n = RAMECC_Monitor value) = the SR of the scanned
 * monitor n has a flag. D1 (5) and D3 (2) monitors are always scanned; D2 monitors (5) only while
 * D2CKRDY = 1. *skipped bit n = monitor n was not scanned (the D2 bits while D2CKRDY = 0, else 0):
 * a skipped monitor has *mask bit 0 and that does NOT mean clean. Returns SPL_OK when *skipped = 0,
 * else SPL_BUSY with *mask and *skipped still filled (output exception of METHOD 1.8): handle the
 * monitors in *mask whatever the return code, scan the D2 monitors again later (bounded by the
 * caller). PARAM: NULL mask or skipped (outputs unchanged). */
/* Level: PARAM[F] BUSY[r] */
SPL_Status RAMECC_GetErrorMonitors(uint32_t *mask, uint32_t *skipped);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_RAMECC_H */
