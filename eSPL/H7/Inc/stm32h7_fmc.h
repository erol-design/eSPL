#ifndef STM32H7_FMC_H
#define STM32H7_FMC_H
/* FMC driver, v0.9 (Docs/v0.9_FMC_CONTRACT.md): the flexible memory controller (one instance, no instance argument).
 * RM0433 Rev 9 section 22. Scope: global bits of FMC_BCR1 (FMCEN, BMAP, WFDIS, CCLKEN), the NOR / PSRAM / SRAM controller
 * (bank 1, sub-banks NE1..NE4) and the SDRAM controller (SDRAM banks 1 / 2). The NAND controller is out of scope. A
 * register-level driver: the SDRAM mode register content, NOR command sequences, the PSRAM configuration register and the
 * conversion of datasheet times into clock cycles belong to the device layer (the caller).
 *
 * Common rules: no handle, no static state, no function waits; every register write happens only after all checks passed;
 * reserved bits are kept at their read value (FMC_BCRx bit 7 resets to 1). The driver never accesses the external memory
 * windows (0x6000 0000..0x8FFF FFFF, 0xC000 0000..0xDFFF FFFF).
 * RM0433 22.1: the configuration registers are written while the FMC is disabled; only SDCMR (commands) and SDRTR REIE / CRE
 * change on the fly. So every configuration writer (FMC_ConfigGlobal, FMC_NORSRAM_Init / Enable / Disable, FMC_SDRAM_Init)
 * returns SPL_ERR_STATE while FMC_BCR1.FMCEN = 1, and the refresh count is written once while the FMC runs (first write).
 * Change of SDCLK or of the refresh rate after start-up (RM 22.1): FMC_SDRAM_SendCommand(SELF_REFRESH), FMC_Disable, the new
 * settings, FMC_Enable, FMC_SDRAM_SendCommand(CLK_ENABLE).
 *
 * Usage (SDRAM, RM 22.9.3): RCC_EnablePeriphClock(RCC_PERIPH_FMC), RCC_SetFmcKernelSource, GPIO alternate functions,
 * FMC_SDRAM_Init (bank 1 first when two devices are used), FMC_Enable, then FMC_SDRAM_SendCommand CLK_ENABLE, wait (typ.
 * 100 us), PALL, wait tRP, AUTO_REFRESH (n), wait n x tRFC, LOAD_MODE, wait tMRD, then FMC_SDRAM_SetRefreshCount
 * (FMC_SDRAM_CalcRefreshCount). NOR / PSRAM / SRAM: FMC_NORSRAM_Init, FMC_NORSRAM_Enable, FMC_Enable.
 *
 * Caller duties (all APIs): the bus clock (RCC_PERIPH_FMC) and the kernel clock (fmc_ker_ck at most 300 / 250 / 200 / 133 MHz
 * for VOS0 / 1 / 2 / 3, not checked); GPIO alternate functions; NVIC (FMC_IRQn) and its handler (it clears RE with
 * FMC_SDRAM_ClearRefreshError); every access through the memory windows; all waits of the SDRAM start-up (the H7 FMC has no
 * command busy flag, HW-951); with two SDRAM devices: PALL and AUTO_REFRESH to both targets at once, the same SDCLK / RBURST /
 * RPIPE / TWR / TXSR and the slowest TRP / TRC in both FMC_SDRAM_Init calls; with one device the unused CTB bit stays 0;
 * re-initialize the SDRAM after a system reset that hit an SDRAM access before any NOR / SRAM access (RM 22.9.3); serialize
 * all callers (every write is a read-modify-write of shared registers).
 * MPU, cache and default map (caller; contract table): the default map (MPU off) makes 0x6000 0000..0x7FFF FFFF Normal
 * write-back and executable but 0xC000 0000..0xDFFF FFFF Device and execute-never (RM0433 Table 7): the SDRAM at its default
 * address 0xC000 0000 is uncached, not executable and must not see unaligned accesses. Either map that window Normal with the
 * MPU, or swap the banks (FMC_ConfigGlobal bank_map = FMC_BANKMAP_SWAP: SDRAM at 0x6000 0000 / 0x7000 0000). The library
 * background region 0 gives no access to 4 GB (MPU_Enable): every FMC window in use is mapped by the caller
 * (FMC_GetBankAddress gives the base for the current BMAP). Sub-bank 1 is enabled after reset (MBKEN = 1): disable unused
 * sub-banks (FMC_NORSRAM_Disable) or keep the MPU on, so that speculative reads of the CPU never reach an empty bus (HW-959).
 * A synchronous PSRAM's own configuration register is written through a Device / Strongly-ordered window (RM 22.7.5).
 *
 * Status codes (METHOD 1.12): PARAM and the STATE answers on software bits (FMCEN, SDCLK, CCLKEN / BURSTEN, SDCMR.MODE,
 * SDRTR.COUNT, SDTRx) are SPL_REQUIRE (FULL only); the answers on hardware status (SDSR.MODESx, BMAP = 11) are plain returns.
 *
 * ERRATA ES0392 2.6.1 (CALLER): a synchronous burst read ends with two dummy read accesses (no functional failure); read-sensitive
 * synchronous devices (FIFOs) see them.
 * ERRATA ES0392 2.6.3: silicon revisions Y / W only (not supported by this library, stm32h7_dbgmcu.h).
 * ERRATA ES0392 2.6.4 (CALLER): unaligned reads are not supported: build code that accesses the FMC windows with aligned
 * accesses only (Arm Compiler 6: -mno-unaligned-access).
 * ERRATA ES0392 2.6.5 (CALLER): with the continuous clock and CLKDIV = 2 the PSRAM clock duty cycle changes after a transfer;
 * if the PSRAM needs the continuous clock and its tCLKmin is not met, use CLKDIV = 3. The driver does not refuse CLKDIV = 2.
 * ERRATA ES0392 2.6.6 / 2.6.7 (documentation): tRCD and tXSR are replaced by TWR + 1 cycles when TWR is larger; with TWR = 0000
 * a burst write cut by an auto-refresh gets 2 recovery cycles. Both lengthen the delays (the safe direction). */
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* NOR / PSRAM / SRAM sub-bank (chip select NEx). */
#define FMC_NORSRAM_BANK1 1U
#define FMC_NORSRAM_BANK2 2U
#define FMC_NORSRAM_BANK3 3U
#define FMC_NORSRAM_BANK4 4U

/* FMC_BCRx.MTYP (11 is reserved). */
#define FMC_MEMTYPE_SRAM 0U
#define FMC_MEMTYPE_PSRAM 1U
#define FMC_MEMTYPE_NOR 2U

/* FMC_BCRx.MWID and FMC_SDCRx.MWID (11 is reserved). */
#define FMC_WIDTH_8 0U
#define FMC_WIDTH_16 1U
#define FMC_WIDTH_32 2U

/* FMC_BCRx.CPSIZE (RM0433 lists only these codes; 011 = 512 bytes is not listed on H7, HW-958). */
#define FMC_CRAM_PAGE_NONE 0U
#define FMC_CRAM_PAGE_128 1U
#define FMC_CRAM_PAGE_256 2U
#define FMC_CRAM_PAGE_1024 4U

/* FMC_BTRx / BWTRx.ACCMOD (used only with EXTMOD = 1). */
#define FMC_ACCESS_MODE_A 0U
#define FMC_ACCESS_MODE_B 1U
#define FMC_ACCESS_MODE_C 2U
#define FMC_ACCESS_MODE_D 3U

/* FMC_BCR1.BMAP (11 is reserved). RM0433 22.6 Table 156. */
#define FMC_BANKMAP_DEFAULT 0U /* NOR / PSRAM 0x6000 0000, SDRAM 1 0xC000 0000 (alias 0x7000 0000?, HW-964), SDRAM 2 0xD000 0000. */
#define FMC_BANKMAP_SWAP 1U    /* SDRAM 1 0x6000 0000, SDRAM 2 0x7000 0000, NOR / PSRAM 0xC000 0000. */
#define FMC_BANKMAP_SDRAM2 2U  /* SDRAM 2 also at 0x7000 0000 (and still at 0xD000 0000). */

/* FMC_GetBankAddress regions. */
#define FMC_REGION_NORSRAM1 0U /* NE1, 64 MB */
#define FMC_REGION_NORSRAM2 1U /* NE2, 64 MB */
#define FMC_REGION_NORSRAM3 2U /* NE3, 64 MB */
#define FMC_REGION_NORSRAM4 3U /* NE4, 64 MB */
#define FMC_REGION_SDRAM1 4U   /* SDNE0, 256 MB */
#define FMC_REGION_SDRAM2 5U   /* SDNE1, 256 MB */

/* SDRAM banks (FMC_SDRAM_Init). */
#define FMC_SDRAM_BANK1 1U
#define FMC_SDRAM_BANK2 2U

/* FMC_SDRAM_SendCommand target mask (FMC_SDCMR.CTB1 / CTB2). */
#define FMC_SDRAM_TARGET_BANK1 FMC_SDCMR_CTB1
#define FMC_SDRAM_TARGET_BANK2 FMC_SDCMR_CTB2
#define FMC_SDRAM_TARGET_BOTH (FMC_SDRAM_TARGET_BANK1 | FMC_SDRAM_TARGET_BANK2)

/* FMC_SDCMR.MODE command codes (111 is reserved). */
#define FMC_SDRAM_CMD_NORMAL 0U       /* Leave self-refresh / power-down. */
#define FMC_SDRAM_CMD_CLK_ENABLE 1U   /* SDCKE high: the clock reaches the memory. */
#define FMC_SDRAM_CMD_PALL 2U         /* Precharge all banks. */
#define FMC_SDRAM_CMD_AUTO_REFRESH 3U /* auto_refresh_number + 1 auto-refresh cycles; the caller issues PALL first. */
#define FMC_SDRAM_CMD_LOAD_MODE 4U    /* Load mode register = mode_register. */
#define FMC_SDRAM_CMD_SELF_REFRESH 5U
#define FMC_SDRAM_CMD_POWER_DOWN 6U

/* FMC_SDRAM_GetStatus fields (FMC_SDSR). MODESx: 00 normal, 01 self-refresh, 10 power-down. */
#define FMC_SDRAM_STATUS_RE FMC_SDSR_RE
#define FMC_SDRAM_STATUS_MODES1_MASK FMC_SDSR_MODES1_Msk
#define FMC_SDRAM_STATUS_MODES1_SHIFT FMC_SDSR_MODES1_Pos
#define FMC_SDRAM_STATUS_MODES2_MASK FMC_SDSR_MODES2_Msk
#define FMC_SDRAM_STATUS_MODES2_SHIFT FMC_SDSR_MODES2_Pos
#define FMC_SDRAM_MODES_NORMAL 0U
#define FMC_SDRAM_MODES_SELF_REFRESH 1U
#define FMC_SDRAM_MODES_POWER_DOWN 2U

/* FMC_SDRTR.COUNT limits: the largest RM0433 minimum (58 SDCLK cycles; the RM also gives 41 and 0x34, HW-954) and the field
 * maximum. */
#define FMC_SDRAM_REFRESH_COUNT_MIN 58U
#define FMC_SDRAM_REFRESH_COUNT_MAX 0x1FFFU

/* Global FMC_BCR1 bits (FMC_ConfigGlobal). Every field is a register code. */
typedef struct
{
    uint8_t bank_map;           /* FMC_BANKMAP_x (BMAP). */
    uint8_t write_fifo_disable; /* WFDIS 0 / 1: 1 disables the write FIFO of every controller. */
    uint8_t continuous_clock;   /* CCLKEN 0 / 1: FMC_CLK runs continuously (sub-bank 1 must be synchronous, FMC_Enable). */
} FMC_GlobalTypeDef;

/* FMC_BCRx fields. Every field is a register code, not a time; booleans are 0 / 1. */
typedef struct
{
    uint8_t mem_type;      /* FMC_MEMTYPE_x (MTYP). */
    uint8_t data_width;    /* FMC_WIDTH_x (MWID). */
    uint8_t mux;           /* MUXEN: address / data multiplexed (NOR and PSRAM only). */
    uint8_t flash_access;  /* FACCEN: NOR access enable (a NOR bank with 0 answers an AXI error). */
    uint8_t burst;         /* BURSTEN: synchronous read (NOR and PSRAM only). */
    uint8_t wait_polarity; /* WAITPOL: 1 = NWAIT active high. */
    uint8_t wait_config;   /* WAITCFG: 1 = NWAIT active during the wait state (not PSRAM). */
    uint8_t write_enable;  /* WREN: 0 = writes answer an AXI error. */
    uint8_t wait_enable;   /* WAITEN: NWAIT in synchronous mode. */
    uint8_t extended_mode; /* EXTMOD: separate write timing (BWTRx). */
    uint8_t async_wait;    /* ASYNCWAIT: NWAIT in asynchronous mode (needs data_setup >= 4). */
    uint8_t cram_page;     /* FMC_CRAM_PAGE_x (CPSIZE, PSRAM only). */
    uint8_t write_burst;   /* CBURSTRW: synchronous write (PSRAM only). */
} FMC_NORSRAM_InitTypeDef;

/* FMC_BTRx / FMC_BWTRx fields (register codes, fmc_ker_ck cycles unless noted). */
typedef struct
{
    uint8_t addr_setup;     /* ADDSET 0..15 (>= 1 in muxed mode, mode D and mode 1 with PSRAM). */
    uint8_t addr_hold;      /* ADDHLD 1..15. */
    uint8_t data_setup;     /* DATAST 1..255. */
    uint8_t bus_turnaround; /* BUSTURN 0..15. */
    uint8_t clk_div;        /* CLKDIV 1..15: FMC_CLK = fmc_ker_ck / (clk_div + 1); 0 in a write timing (no field). */
    uint8_t data_latency;   /* DATLAT 0..15: clk_div + 2 FMC_CLK; 0 for PSRAM and in a write timing. */
    uint8_t access_mode;    /* FMC_ACCESS_MODE_x (with extended_mode = 1). */
} FMC_NORSRAM_TimingTypeDef;

/* FMC_SDCRx fields (register codes). sdclk_period, read_burst and read_pipe are common to both banks (FMC_SDCR1). */
typedef struct
{
    uint8_t column_bits;    /* NC 0..3: 8..11 column address bits. */
    uint8_t row_bits;       /* NR 0..2: 11..13 row address bits. */
    uint8_t data_width;     /* FMC_WIDTH_x (MWID). */
    uint8_t internal_banks; /* NB 0: two, 1: four internal banks. */
    uint8_t cas_latency;    /* CAS 1..3 SDCLK cycles. */
    uint8_t write_protect;  /* WP 0 / 1 (reset value 1: writes are ignored with an AXI error). */
    uint8_t sdclk_period;   /* SDCLK 2 / 3: SDCLK = fmc_ker_ck / 2 or / 3. */
    uint8_t read_burst;     /* RBURST 0 / 1: anticipate reads into the read FIFO. */
    uint8_t read_pipe;      /* RPIPE 0..2 fmc_ker_ck cycles after the CAS latency. */
} FMC_SDRAM_InitTypeDef;

/* FMC_SDTRx fields (register codes 0..15). Cycles of SDCLK: code + 1, self_refresh_time: code + 2. row_cycle and rp_delay
 * are common (FMC_SDTR1): with two devices pass the slowest values. */
typedef struct
{
    uint8_t load_to_active;    /* TMRD. */
    uint8_t exit_self_refresh; /* TXSR. */
    uint8_t self_refresh_time; /* TRAS. */
    uint8_t row_cycle;         /* TRC (also tRFC). */
    uint8_t write_recovery;    /* TWR: TWR >= TRAS - TRCD and TWR >= TRC - TRCD - TRP (cycles). */
    uint8_t rp_delay;          /* TRP. */
    uint8_t rcd_delay;         /* TRCD. */
} FMC_SDRAM_TimingTypeDef;

/* One FMC_SDCMR command. */
typedef struct
{
    uint8_t mode;                /* FMC_SDRAM_CMD_x. */
    uint8_t target;              /* Non-zero subset of FMC_SDRAM_TARGET_BOTH. */
    uint16_t mode_register;       /* MRD 0..0x3FFF (LOAD_MODE only, written 0 otherwise). */
    uint16_t auto_refresh_number; /* NRFS 0..15: code + 1 refresh cycles (AUTO_REFRESH only, written 0 otherwise). */
} FMC_SDRAM_CommandTypeDef;   /* no padding (-Wpadded) */

/* ---- Global ---- */

/* Writes FMC_BCR1 BMAP, WFDIS and CCLKEN (read-modify-write, FMCEN and the sub-bank 1 fields kept). FMCEN = 1: SPL_ERR_STATE.
 * Caller: re-map the MPU windows after a BMAP change. */
/* Level: PARAM[F] STATE[F] */
SPL_Status FMC_ConfigGlobal(const FMC_GlobalTypeDef *cfg);
/* Sets FMC_BCR1.FMCEN (no write when already set). SPL_ERR_STATE when CCLKEN = 1 and sub-bank 1 is not synchronous (BURSTEN = 0
 * and CBURSTRW = 0; RM CCLKEN note). */
/* Level: STATE[F] */
SPL_Status FMC_Enable(void);
/* Clears FMC_BCR1.FMCEN (no write when already clear). SPL_ERR_STATE while the SDRAM refresh runs (SDRTR.COUNT != 0 and SDCLK on)
 * and no SDRAM bank is in self-refresh (FMC_SDSR.MODESx): disabling would stop the refresh (power-down is not enough).
 * Caller: with two SDRAM devices put both in self-refresh first (one is enough for the guard). The same holds before D1 Stop
 * and before a change of fmc_ker_ck (PLL1, system clock, prescalers, per_ck: RCC does not guard them for the FMC). */
/* Level: STATE[r] */
SPL_Status FMC_Disable(void);
/* *address = base of region (FMC_REGION_x) for the current FMC_BCR1.BMAP (contract table). SPL_ERR_STATE when BMAP = 11 is found.
 * Reads FMC_BCR1 only (needs the bus clock). */
/* Level: PARAM[F] STATE[r] */
SPL_Status FMC_GetBankAddress(uint32_t region, uint32_t *address);

/* ---- NOR / PSRAM / SRAM ---- */

/* Writes BTRx = timing, BWTRx = write_timing (extended_mode = 1) or the field reset values (extended_mode = 0), then BCRx with
 * MBKEN = 0 (enable with FMC_NORSRAM_Enable). Sub-bank 1 keeps the global bits; sub-banks 2..4 write them 0. Rules
 * (SPL_ERR_PARAM): contract table. FMCEN = 1: SPL_ERR_STATE. */
/* Level: PARAM[F] STATE[F] */
SPL_Status FMC_NORSRAM_Init(uint32_t bank, const FMC_NORSRAM_InitTypeDef *init, const FMC_NORSRAM_TimingTypeDef *timing,
                            const FMC_NORSRAM_TimingTypeDef *write_timing);
/* Sets / clears BCRx.MBKEN (no write when already in that state). FMCEN = 1: SPL_ERR_STATE (RM 22.1). An access to a disabled
 * sub-bank answers an AXI error. */
/* Level: PARAM[F] STATE[F] */
SPL_Status FMC_NORSRAM_Enable(uint32_t bank);
/* Level: PARAM[F] STATE[F] */
SPL_Status FMC_NORSRAM_Disable(uint32_t bank);

/* ---- SDRAM ---- */

/* Writes SDCRx and SDTRx (RM 22.9.3 steps 1-2). Bank 2 also writes the common fields of SDCR1 (SDCLK, RBURST, RPIPE) and of
 * SDTR1 (TRC, TRP). SPL_ERR_STATE: FMCEN = 1, or the resulting common TRC / TRP break the TWR rule of the other bank as
 * programmed. Caller: a bank initialized with write_protect = 1 ignores writes (AXI error). */
/* Level: PARAM[F] STATE[F] */
SPL_Status FMC_SDRAM_Init(uint32_t bank, const FMC_SDRAM_InitTypeDef *init, const FMC_SDRAM_TimingTypeDef *timing);
/* Writes FMC_SDCMR (the command is issued at once; no wait, no completion flag: HW-951). SPL_ERR_STATE: FMCEN = 0 or SDCLK off.
 * Caller: the waits between commands; a PALL before an AUTO_REFRESH (RM 22.9.3; SDCMR.MODE is write-only, the driver cannot
 * check the previous command, HW-952). */
/* Level: PARAM[F] STATE[F] */
SPL_Status FMC_SDRAM_SendCommand(const FMC_SDRAM_CommandTypeDef *cmd);
/* Writes FMC_SDRTR.COUNT (REIE kept, CRE 0); the refresh timer starts. count: FMC_SDRAM_REFRESH_COUNT_MIN..MAX. SPL_ERR_STATE when
 * the FMC runs and a count is already programmed (RM: not reprogrammed after start-up), or when count equals
 * TWR + TRP + TRC + TRCD + 4 cycles of SDTR1 or SDTR2 (RM SDRTR note). */
/* Level: PARAM[F] STATE[F] */
SPL_Status FMC_SDRAM_SetRefreshCount(uint32_t count);
/* Pure: *count = floor(sdclk_hz x refresh_ms / (1000 x rows)) - 20 (RM SDRTR: 20 SDCLK margin; 64-bit intermediate).
 * SPL_ERR_PARAM: NULL or a zero argument (FULL), a result outside FMC_SDRAM_REFRESH_COUNT_MIN..MAX (every level). No register
 * access. */
/* Level: PARAM[F,r] */
SPL_Status FMC_SDRAM_CalcRefreshCount(uint32_t sdclk_hz, uint32_t refresh_ms, uint32_t rows, uint32_t *count);
/* Writes FMC_SDRTR.CRE = 1 (COUNT and REIE written back unchanged, HW-955), then reads SDSR back (METHOD 1.7). */
/* Level: - */
SPL_Status FMC_SDRAM_ClearRefreshError(void);
/* Sets (enable = 1) or clears FMC_SDRTR.REIE (COUNT kept, CRE 0). Caller: clear a stale RE first (else the interrupt fires at
 * once); NVIC and handler are the caller's. */
/* Level: PARAM[F] */
SPL_Status FMC_SDRAM_ITConfig(uint8_t enable);
/* *status = FMC_SDSR (RE, MODES1, MODES2; no side effect). */
/* Level: PARAM[F] */
SPL_Status FMC_SDRAM_GetStatus(uint32_t *status);

#ifdef __cplusplus
}
#endif
#endif /* STM32H7_FMC_H */
