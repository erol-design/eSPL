#ifndef STM32H7_QUADSPI_H
#define STM32H7_QUADSPI_H
/* QUADSPI driver, v0.8 (Docs/v0.8_QUADSPI_DLYB_CONTRACT.md): the Quad-SPI interface (one instance, no instance argument).
 * RM0433 Rev 9 section 23. A register-level command engine: flash command codes, page / sector boundaries, write enable,
 * busy polling of the memory and its timing belong to the device layer (the caller).
 *
 * Common rules: no handle, no static state, no function waits; every register write happens only after all checks passed;
 * CR read-modify-writes never copy the self-clearing ABORT back (while ABORT is pending a CR writer returns SPL_BUSY).
 * Usage: RCC_EnablePeriphClock(RCC_PERIPH_QSPI) (this also clocks the DLYB), RCC_SetQspiKernelSource, GPIO alternate
 * functions, QSPI_Init (interrupts masked, see ERRATA), QSPI_Enable, QSPI_ClearFlags, then per command QSPI_CommConfig (plus
 * QSPI_SetAddress / QSPI_TryWrite* / QSPI_TryRead* as QSPI_GetStartTrigger reports); stop with QSPI_Abort + QSPI_AbortPoll.
 *
 * Caller duties (all APIs): the memory regions (flash / RAM base and size, linker script and part map: the driver has no region
 * constants; FSIZE and the MPU window must match the real memory); the bus clock and the kernel clock (RCC); GPIO alternate functions of CLK / NCS / IO pins; NVIC
 * (QUADSPI_IRQn) and the handler (it clears TE / TC / SM / TO with QSPI_ClearFlags); MDMA channel setup (quadspi_ft_trg /
 * quadspi_tc_trg; the QUADSPI has no DMAEN bit); never access the 0x9000 0000 bank before memory-mapped mode is configured;
 * FSIZE must cover the memory (TEF / bus fault otherwise); serialize all callers (one owner; an ISR that services the FIFO
 * must be the only DR user while a command runs); bound every retry loop on SPL_BUSY / SPL_WOULD_BLOCK (a FIFO nobody
 * services never drains, the driver cannot tell a stalled transfer from a running one).
 * MPU and cache rules of the memory-mapped window (caller): the library background region 0 gives no access to 4 GB, so map
 * the window; Normal WBWA with MPU_AP_RO (WBWA with NONE / PRIV_RW / PRIV_RO is refused, ES0392 2.1.2); window size at most the
 * memory size and at least 32 bytes (one cache line) below the FSIZE region end (ES0392 2.7.5); invalidate the D-cache range
 * after an indirect program / erase; do not touch the window (speculative reads included) while the QUADSPI is not in
 * memory-mapped mode; routines that stop or reconfigure the QUADSPI must not run from the bank (contract, HW-807).
 *
 * Status codes (METHOD 1.12): PARAM and the STATE answers on software bits (EN, PRESCALER, SSHIFT, QSPISEL, CCR fields) are
 * SPL_REQUIRE (FULL only); the busy gate, trigger gate and the data path answers (BUSY, FLEVEL, TCF, SMF, TEF, FTF, ABORT)
 * are plain returns at every level.
 *
 * ERRATA ES0392 2.7.2: an indirect read with no instruction, address or alternate phase needs >= 2 dummy cycles: QSPI_CommConfig
 * returns SPL_ERR_PARAM otherwise.
 * ERRATA ES0392 2.7.3: CCR = 0 hangs the peripheral; every accepted command has CCR != 0 (the empty command is refused).
 * Recovery if it ever happens: QSPI_Disable, then QSPI_Enable.
 * ERRATA ES0392 2.7.4: QSPI_Init runs the timing workaround (CR = 0, CR = 0xFF000001, CCR = 0x20000000 twice, CR = 0) after
 * reset and after memory-mapped mode (CCR != 0x20000000), then leaves CCR = 0x20000000. Mask interrupts around QSPI_Init: the
 * last store must follow the first CCR store within 127 kernel clocks. If BUSY is still high after the sequence QSPI_Init
 * returns SPL_BUSY: call it again (the sequence is not repeated). QSPI_CommConfig refuses to leave memory-mapped mode
 * directly (SPL_ERR_STATE): QSPI_Disable + QSPI_Init first.
 * ERRATA ES0392 2.7.5: a memory-mapped read of the last byte of the FSIZE region returns 0x00 and a repeated read stalls the
 * AXI bus: keep a margin (see the window rule above) or read that byte in indirect mode (caller).
 * ERRATA ES0392 2.7.6: with QSPISEL = rcc_hclk3 and an odd division factor (PRESCALER even, 0 included) the clock duty cycle is not 50%: QSPI_Init refuses that
 * combination (SPL_ERR_STATE); use an odd PRESCALER, pll1_q_ck or per_ck. QSPI_StartFreeRunningClock gives the DLYB tuning clock (RM 23.3.8). */
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* QUADSPI_CCR field codes (RM0433 23.5.6). */
#define QSPI_FMODE_INDIRECT_WRITE 0U
#define QSPI_FMODE_INDIRECT_READ 1U
#define QSPI_FMODE_AUTO_POLLING 2U
#define QSPI_FMODE_MEMORY_MAPPED 3U

/* IMODE / ADMODE / ABMODE / DMODE. */
#define QSPI_LINES_NONE 0U
#define QSPI_LINES_1 1U
#define QSPI_LINES_2 2U
#define QSPI_LINES_4 3U

/* ADSIZE / ABSIZE. */
#define QSPI_SIZE_8 0U
#define QSPI_SIZE_16 1U
#define QSPI_SIZE_24 2U
#define QSPI_SIZE_32 3U

/* Register write that starts the programmed command (RM0433 23.3.5, 23.3.12), returned by QSPI_GetStartTrigger. */
#define QSPI_TRIGGER_CCR 0U /* CCR write (QSPI_CommConfig) starts it. */
#define QSPI_TRIGGER_AR 1U  /* AR write (QSPI_SetAddress) starts it. */
#define QSPI_TRIGGER_DR 2U  /* First DR write (QSPI_TryWrite*) starts it. */
#define QSPI_TRIGGER_AHB 3U /* First memory-mapped read access starts it. */

/* QUADSPI_SR flags (QSPI_GetStatus). TE / TC / SM / TO are cleared through QSPI_ClearFlags (FCR bit at the same position,
 * RM0433 23.5.4); FT is hardware managed. */
#define QSPI_FLAG_TE QUADSPI_SR_TEF
#define QSPI_FLAG_TC QUADSPI_SR_TCF
#define QSPI_FLAG_FT QUADSPI_SR_FTF
#define QSPI_FLAG_SM QUADSPI_SR_SMF
#define QSPI_FLAG_TO QUADSPI_SR_TOF
#define QSPI_FLAG_BUSY QUADSPI_SR_BUSY
#define QSPI_SR_FLEVEL_MASK QUADSPI_SR_FLEVEL_Msk
#define QSPI_SR_FLEVEL_SHIFT QUADSPI_SR_FLEVEL_Pos
#define QSPI_FLAGS_CLEARABLE (QSPI_FLAG_TE | QSPI_FLAG_TC | QSPI_FLAG_SM | QSPI_FLAG_TO)

/* QUADSPI_CR interrupt enables (QSPI_InterruptConfig). */
#define QSPI_IT_TE QUADSPI_CR_TEIE
#define QSPI_IT_TC QUADSPI_CR_TCIE
#define QSPI_IT_FT QUADSPI_CR_FTIE
#define QSPI_IT_SM QUADSPI_CR_SMIE
#define QSPI_IT_TO QUADSPI_CR_TOIE
#define QSPI_IT_ALL (QSPI_IT_TE | QSPI_IT_TC | QSPI_IT_FT | QSPI_IT_SM | QSPI_IT_TO)

/* Raw RM field values (RM0433 23.5.1 CR, 23.5.2 DCR). */
typedef struct
{
    uint8_t prescaler;      /* CR.PRESCALER 0..255: CLK = ker_ck / (prescaler + 1). */
    uint8_t fifo_threshold; /* CR.FTHRES 0..31: FTF at fifo_threshold + 1 bytes (see the FTHRES >= 13 note, contract). */
    uint8_t sample_shift;   /* CR.SSHIFT 0 / 1 (must be 0 for DDR commands). */
    uint8_t dual_flash;     /* CR.DFM 0 / 1. */
    uint8_t flash_select;   /* CR.FSEL 0: FLASH 1, 1: FLASH 2 (ignored when DFM = 1). */
    uint8_t flash_size;     /* DCR.FSIZE 0..31: 2^(flash_size + 1) bytes (memory-mapped: at most 256 MB). */
    uint8_t cs_high_time;   /* DCR.CSHT 0..7: NCS high >= cs_high_time + 1 CLK. */
    uint8_t clock_mode;     /* DCR.CKMODE 0: mode 0, 1: mode 3. */
} QSPI_InitTypeDef;

/* One command (RM0433 23.5.5 DLR, 23.5.8 ABR, 23.5.6 CCR). */
typedef struct
{
    uint32_t dlr;        /* DLR: bytes - 1; 0xFFFFFFFF = undefined length; <= 3 for polling. */
    uint32_t abr;        /* ABR: alternate bytes (used when abmode != NONE). */
    uint8_t fmode;       /* QSPI_FMODE_x. */
    uint8_t instruction; /* INSTRUCTION 0..255. */
    uint8_t imode;       /* QSPI_LINES_x. */
    uint8_t admode;      /* QSPI_LINES_x. */
    uint8_t adsize;      /* QSPI_SIZE_x. */
    uint8_t abmode;      /* QSPI_LINES_x. */
    uint8_t absize;      /* QSPI_SIZE_x. */
    uint8_t dcyc;        /* Dummy cycles 0..31. */
    uint8_t dmode;       /* QSPI_LINES_x; NONE only for indirect write. */
    uint8_t sioo;        /* 1: send the instruction only once. */
    uint8_t ddrm;        /* 1: DDR address / alternate / data phases. */
    uint8_t dhhc;        /* 1: DDR hold 1/4 CLK (needs prescaler > 0). */
} QSPI_CommTypeDef;

typedef struct
{
    uint32_t mask;         /* PSMKR: 1 = bit compared. */
    uint32_t match;        /* PSMAR. */
    uint16_t interval;     /* PIR: CLK cycles between two status reads. */
    uint8_t match_or;      /* CR.PMM 0: AND match, 1: OR match. */
    uint8_t stop_on_match; /* CR.APMS 1: polling stops at the first match. */
} QSPI_AutoPollTypeDef;

/* Requires EN = 0 (else SPL_ERR_STATE) and BUSY = 0, ABORT = 0 (else SPL_BUSY). ERRATA 2.7.6: SPL_ERR_STATE for
 * QSPISEL = rcc_hclk3 with an even prescaler (odd division factor). ERRATA 2.7.4: runs the timing workaround first (see the file
 * header). Writes DCR, then the whole CR (EN, ABORT, TCEN, APMS, PMM and all interrupt enables cleared).
 * Caller: mask interrupts around the call; clear the SR flags after QSPI_Enable (the workaround may set flags, HW-805). */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status QSPI_Init(const QSPI_InitTypeDef *init);
/* Sets CR.EN (read-modify-write that never copies ABORT back). ABORT still pending: SPL_BUSY. Caller: QSPI_Init first. */
/* Level: BUSY[r] */
SPL_Status QSPI_Enable(void);
/* Clears CR.EN. Allowed while BUSY = 1 (the RM stop path of auto-polling and memory-mapped mode) and while an ABORT is pending (ERRATA 2.7.3:
 * after a hang EN 0 -> 1 is the only recovery; ABORT is written 0). */
/* Level: - */
SPL_Status QSPI_Disable(void);

/* Writes DLR, ABR, then CCR (CCR last: it may be the start trigger). Needs BUSY = 0 (busy gate, contract). When the CCR write is
 * the trigger: EN = 1, TEF = 0 (else SPL_ERR_HW), TCF = 0 and SMF = 0 (else SPL_ERR_STATE). Refuses the empty command and
 * an indirect read with only a data phase and fewer than 2 dummy cycles (ERRATA 2.7.3, 2.7.2: SPL_ERR_PARAM). SPL_ERR_STATE when
 * the current CCR is memory-mapped and cmd is not (ERRATA 2.7.4), for DDR with SSHIFT = 1 or PRESCALER = 0, and for DHHC with
 * PRESCALER = 0. Caller: the command content must match the memory datasheet (device layer); for auto-polling call
 * QSPI_AutoPollingConfig first. */
/* Level: PARAM[F,r] STATE[F,r] HW[r] BUSY[r] */
SPL_Status QSPI_CommConfig(const QSPI_CommTypeDef *cmd);
/* Pure: which register write starts cmd (QSPI_TRIGGER_x). No register access. */
/* Level: PARAM[F] */
SPL_Status QSPI_GetStartTrigger(const QSPI_CommTypeDef *cmd, uint32_t *trigger);
/* DLR / ABR setters between commands: BUSY = 0 required; never a trigger. With DFM = 1 DL[0] reads back 1. Caller: write them
 * before the trigger of the command that uses them. */
/* Level: PARAM[F] STATE[r] BUSY[r] */
SPL_Status QSPI_SetDataLength(uint32_t dlr);
/* ABR write; same rules as QSPI_SetDataLength. */
/* Level: STATE[r] BUSY[r] */
SPL_Status QSPI_SetAlternateBytes(uint32_t abr);
/* AR write. SPL_ERR_STATE when the current CCR has no address phase or is memory-mapped (the RM ignores AR writes there).
 * Trigger rules as for QSPI_CommConfig when AR starts the command. Caller: the address must respect the memory's page / sector
 * boundaries (device layer). */
/* Level: PARAM[F] STATE[F,r] HW[r] BUSY[r] */
SPL_Status QSPI_SetAddress(uint32_t address);

/* Indirect write FIFO (FMODE = 00). A byte / half-word / word DR access adds 1 / 2 / 4 bytes. With BUSY = 0 the write is the
 * start trigger (trigger gate). The FIFO (32 bytes) has fewer free bytes than the width: SPL_WOULD_BLOCK while BUSY = 1 (the
 * transfer drains it), SPL_ERR_STATE while BUSY = 0 (nothing drains it). Caller: write the DLR + 1 bytes of the command (undefined
 * length: end with QSPI_Abort) and keep servicing the FIFO until TCF (a FIFO not refilled stalls the transfer with BUSY = 1). */
/* Level: STATE[r] HW[r] BUSY[r] WOULD_BLOCK[r] */
SPL_Status QSPI_TryWrite8(uint8_t data);
/* Level: STATE[r] HW[r] BUSY[r] WOULD_BLOCK[r] */
SPL_Status QSPI_TryWrite16(uint16_t data);
/* Level: STATE[r] HW[r] BUSY[r] WOULD_BLOCK[r] */
SPL_Status QSPI_TryWrite32(uint32_t data);
/* Indirect read FIFO (FMODE = 01) or the last polled status (FMODE = 10). SPL_WOULD_BLOCK while fewer than width bytes are
 * available and more are coming; SPL_ERR_STATE when they never come (read the tail narrower). DESTRUCTIVE: on SPL_OK the bytes
 * are popped from the FIFO (FMODE = 01) or FTF is cleared (FMODE = 10). Caller: keep reading until all DLR + 1 bytes are taken
 * (a full FIFO that is not emptied stalls the transfer with BUSY = 1). */
/* Level: PARAM[F] STATE[r] HW[r] BUSY[r] WOULD_BLOCK[r] */
SPL_Status QSPI_TryRead8(uint8_t *data);
/* Level: PARAM[F] STATE[r] HW[r] BUSY[r] WOULD_BLOCK[r] */
SPL_Status QSPI_TryRead16(uint16_t *data);
/* Level: PARAM[F] STATE[r] HW[r] BUSY[r] WOULD_BLOCK[r] */
SPL_Status QSPI_TryRead32(uint32_t *data);

/* Raw SR read (no side effects). */
/* Level: PARAM[F] */
SPL_Status QSPI_GetStatus(uint32_t *sr);
/* Writes FCR = flags; flags: non-zero subset of QSPI_FLAGS_CLEARABLE. Reads SR back (METHOD 1.7). */
/* Level: PARAM[F] */
SPL_Status QSPI_ClearFlags(uint32_t flags);

/* Requests CR.ABORT (self-clearing). SPL_OK without a write when BUSY = 0 or ABORT is already pending. Then poll
 * QSPI_AbortPoll; TCF is set by the abort (clear it with QSPI_ClearFlags). Caller: the memory may be left mid-command (a
 * program or erase that was started): recover it at the device layer. */
/* Level: - */
SPL_Status QSPI_Abort(void);
/* SPL_OK: no abort pending and BUSY = 0. SPL_WOULD_BLOCK: ABORT still set. SPL_ERR_STATE: BUSY = 1 without an abort request
 * (call QSPI_Abort). Caller: bound the poll loop (no timeout here). */
/* Level: STATE[r] WOULD_BLOCK[r] */
SPL_Status QSPI_AbortPoll(void);

/* PSMKR, PSMAR, PIR, then CR.PMM / APMS. BUSY = 0 required. Call before the QSPI_CommConfig (FMODE = 10) that may start
 * polling. With stop_on_match = 0 polling runs until QSPI_Abort. */
/* Level: PARAM[F] STATE[r] BUSY[r] */
SPL_Status QSPI_AutoPollingConfig(const QSPI_AutoPollTypeDef *cfg);
/* LPTR = timeout, then CR.TCEN = enable. BUSY = 0 required. QSPI_Init leaves the timeout off: in memory-mapped mode NCS then
 * stays active after the last access until QSPI_Abort (supply current, the memory stays out of standby). */
/* Level: PARAM[F] STATE[r] BUSY[r] */
SPL_Status QSPI_MemoryMappedTimeout(uint16_t timeout, uint8_t enable);
/* Free-running clock mode (CCR = FRCM, RM0433 23.3.8): the clock runs continuously, NCS stays high, the data lines are released,
 * BUSY is set. Needed as the clock input while a DLYB_QUADSPI is tuned (RM 24.3.4, HW-801). SPL_ERR_STATE while EN = 0; busy
 * gate otherwise. Leave it with QSPI_Abort + QSPI_AbortPoll (then clear TCF); every other writer returns SPL_ERR_STATE while it
 * runs. CCR = 0x20000000 is also the value QSPI_Init leaves (ERRATA 2.7.4), so a following QSPI_Init skips the workaround. */
/* Level: STATE[F,r] BUSY[r] */
SPL_Status QSPI_StartFreeRunningClock(void);
/* Sets (enable = 1) or clears (enable = 0) the CR enables in mask (non-zero subset of QSPI_IT_ALL). Caller: clear stale SR
 * flags (QSPI_ClearFlags) before enabling, else the interrupt fires at once; NVIC and handler are the caller's. */
/* Level: PARAM[F] */
SPL_Status QSPI_InterruptConfig(uint32_t mask, uint8_t enable);

#ifdef __cplusplus
}
#endif
#endif /* STM32H7_QUADSPI_H */
