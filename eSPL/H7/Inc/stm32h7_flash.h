#ifndef STM32H7_FLASH_H
#define STM32H7_FLASH_H
#include <stddef.h>
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"
#include "stm32h7_pwr.h"

/* Embedded flash: read latency, ECC status and size (RM0433 Rev 9 sections 4.3.8, 4.7.7, 4.9;
 * Docs/v0.2_FLASH_CONTRACT.md) and, since v0.4B, flash program / erase (RM0433 4.3.9, 4.3.10,
 * 4.5.1, 4.7; Docs/v0.4B_FLASH_PROG_CONTRACT.md).
 *
 * The CMSIS FLASH_SIZE macro is never used (HW-006: it turns 0xFFFF / 0x0000 into 2 MB).
 *
 * Program / erase in short (details in the contract): no static state, no software waits. Each bank
 * has its own KEYRx / CRx / SRx / CCRx set and runs one operation at a time; the two banks are
 * independent. HARDWARE STALL (code review K-1, RM0433 4.3.3 / 4.3.7: one read or write operation
 * at a time on a bank): any CPU read of a bank that is programming or erasing waits until the
 * operation ends (sector erase up to seconds). F_SIZE (FLASH_GetSize) lives in bank-1 system flash,
 * so the Start APIs of bank 2 return SPL_BUSY while bank 1 is busy instead of reading it; start the
 * bank-2 operation first, then the bank-1 one, to run both banks in parallel. Code, ISRs, vector
 * table and data the CPU reads while an operation runs must not sit in the busy bank (caller duty
 * below). Start APIs return when the operation is queued (SPL_OK); FLASH_PollOperation tells when
 * it is done (QW | BSY | WBNE = 0 and no error flag; EOP is informative only, provisional U-11).
 * Error flags are never cleared by an API except FLASH_ClearOpFlags. A Start call that returns
 * SPL_OK leaves its phase bit (SER / BER / PG) set on purpose (asynchronous design); only
 * FLASH_StopOperation (caller duty) clears it, also after FLASH_PollOperation returned
 * SPL_ERR_HW (CCL-2 FL-20). The driver does no cache
 * maintenance, never writes option bytes, never sets an interrupt enable bit and never waits.
 *
 * Irreversible: FLASH_EraseSectorStart / FLASH_EraseBankStart (data loss),
 * FLASH_ProgramFlashWordStart (1 -> 0 only; back to 1 needs a sector erase), a wrong key sequence
 * in FLASH_Unlock (CR stays locked until the next system reset).
 *
 * Caller duties (not checked at FAST, see the contract "FAST'ta cagirana kalanlar"): target
 * address, sector and bank valid; FLASH_Unlock done; D-cache off (user decision C-1: enabled
 * D-cache -> SPL_ERR_STATE at FULL); phase order (FLASH_StopOperation between erase and program
 * phases and before FLASH_Lock); target word erased; no code, ISR, vector table or data read from
 * the bank being erased / programmed (put them in the other bank or in RAM; the driver cannot check
 * it); after every Start call FLASH_PollOperation until SPL_OK before any other FLASH API on that
 * bank (and before FLASH_SetLatency on either bank); verify programmed data by reading it back with
 * the D-cache off (SPL_OK from Poll alone is not proof of completion, HW-087); after the operation
 * CACHE_EnableDCache (invalidates) and, if code was changed, CACHE_InvalidateICache. WRHIGHFREQ
 * must be set by FLASH_SetLatency to the Table 17 value before the first operation (the reset value
 * 11 is not in Table 17); PSIZE is fixed to x64 (needs VDD >= 1.8 V). Program / erase is not
 * guaranteed to be consistent across a reset (RM0433 4.3.14): the target sector must be erased
 * again.
 *
 * Provisional user decisions U-1..U-12 (not decided; implemented as proposed in the contract, each
 * marked "provisional" where it acts): U-1 no blocking wrappers, U-2 fixed x64, U-3 erased check
 * (every level since the code review K-2), U-4 no RAM function support, U-5 bank erase present with
 * a key, U-6 FULL-only VTOR check, U-7 no WRHIGHFREQ check at Start, U-8 FLASH_SetLatency BUSY
 * while a bank is busy, U-9 check classes, U-10 old error flags reject a Start, U-11 Poll
 * criterion, U-12 FAST product record. */

#ifdef __cplusplus
extern "C"
{
#endif

typedef enum
{
    FLASH_BANK_1 = 1U,
    FLASH_BANK_2 = 2U
} FLASH_Bank;

typedef struct
{
    uint32_t single_corrected; /* FLASH_SRx.SNECCERR */
    uint32_t double_detected;  /* FLASH_SRx.DBECCERR */
    uint32_t fail_word;        /* FLASH_ECC_FAxR.FAIL_ECC_ADDR (15 bit), valid only with a flag */
    uint32_t fail_offset;      /* fail_word * 32, relative to the user or system area (FL-A5) */
} FLASH_EccStatus;

#define FLASH_ECC_SINGLE 0x1U
#define FLASH_ECC_DOUBLE 0x2U

/* RM0433 Table 17: smallest LATENCY / WRHIGHFREQ for the AXI clock at the given scale.
 * aclk_hz 1..225 MHz (VOS1..3), 1..240 MHz (VOS0). Pure function. */
/* Level: PARAM[F,r] */
SPL_Status FLASH_CalcLatency(uint32_t aclk_hz, PWR_Vos vos, uint32_t *latency,
                             uint32_t *wrhighfreq);

/* latency 0..7, wrhighfreq 0..3. Raising either value is always accepted. Lowering below what the
 * current AXI clock and VOS need (Table 17) -> SPL_ERR_STATE; lowering during a VOS transition ->
 * SPL_BUSY. Read-back mismatch -> SPL_ERR_HW (write done). hse_hz: see RCC_GetClocks.
 * v0.4B (provisional U-8): while either bank has QW, BSY or WBNE set -> SPL_BUSY at every level,
 * ACR not written (RM0433 4.3.9: changing WRHIGHFREQ during program / erase can corrupt the flash
 * content; for LATENCY the rule is a design choice, not an RM statement). The RCC frequency
 * sequence is blocked while an operation runs: retry after FLASH_PollOperation returned SPL_OK. */
/* Level: PARAM[F] STATE[F] HW[r] BUSY[r] */
SPL_Status FLASH_SetLatency(uint32_t latency, uint32_t wrhighfreq, uint32_t hse_hz);

/* LATENCY > 7 (undefined in RM0433) -> SPL_ERR_HW. */
/* Level: PARAM[F] HW[r] */
SPL_Status FLASH_GetLatency(uint32_t *latency, uint32_t *wrhighfreq);

/* Only 1 MB (2 x 512 KB) and 2 MB (2 x 1 MB) are accepted; any other F_SIZE -> SPL_ERR_HW.
 * F_SIZE is bank-1 system flash: the read stalls the CPU while bank 1 programs / erases (code
 * review K-1, HW-088); call it before the first operation or only while bank 1 is idle. The Start
 * APIs of bank 2 avoid it while bank 1 is busy (SPL_BUSY). */
/* Level: PARAM[F] HW[r] */
SPL_Status FLASH_GetSize(uint32_t *total_bytes, uint32_t *bank_bytes);

/* ERRATA ES0392 2.2.6 (design rule, all revisions): the double-error address is taken only from
 * FLASH_ECC_FAxR, never from SCB->BFAR. Only the first error address is kept (RM0433 4.7.7).
 * Read it before FLASH_ClearEccFlags: hardware clears FAxR when both ECC flags are 0. */
/* Level: PARAM[F,r] */
SPL_Status FLASH_GetEccStatus(FLASH_Bank bank, FLASH_EccStatus *st);

/* flags: non-empty subset of FLASH_ECC_SINGLE | FLASH_ECC_DOUBLE. Single write to FLASH_CCRx, then
 * one SRx read. HW (Q-020 2c, every level): a requested flag reads 1 again after the clear (a new
 * ECC error, e.g. the failing word is read again); the caller sees it instead of a false OK. */
/* Level: PARAM[F,r] HW[r] */
SPL_Status FLASH_ClearEccFlags(FLASH_Bank bank, uint32_t flags);

/* ---- v0.4B program / erase (Docs/v0.4B_FLASH_PROG_CONTRACT.md) ---- */

/* Operation flags (our own constants, not SR bit positions). CLEARABLE ones can be cleared with
 * FLASH_ClearOpFlags; BSY / WBNE / QW / CRC_BUSY are read-only status. ERRORS = the flags that
 * make a Start reject (SPL_ERR_HW) and FLASH_PollOperation report SPL_ERR_HW. RDPERR / RDSERR are
 * read-caused and not part of ERRORS. ECC and CRC result flags are not reported here (v0.2
 * FLASH_GetEccStatus). */
#define FLASH_OPF_EOP 0x001U
#define FLASH_OPF_WRPERR 0x002U
#define FLASH_OPF_PGSERR 0x004U
#define FLASH_OPF_STRBERR 0x008U
#define FLASH_OPF_INCERR 0x010U
#define FLASH_OPF_OPERR 0x020U
#define FLASH_OPF_RDPERR 0x040U
#define FLASH_OPF_RDSERR 0x080U
#define FLASH_OPF_CLEARABLE 0x0FFU
#define FLASH_OPF_BSY 0x100U
#define FLASH_OPF_WBNE 0x200U
#define FLASH_OPF_QW 0x400U
#define FLASH_OPF_CRC_BUSY 0x800U
#define FLASH_OPF_ERRORS                                                                           \
    (FLASH_OPF_WRPERR | FLASH_OPF_PGSERR | FLASH_OPF_STRBERR | FLASH_OPF_INCERR | FLASH_OPF_OPERR)

/* Confirmation key of FLASH_EraseBankStart (irreversible, checked at every level). */
#define FLASH_BANK_ERASE_KEY 0xBA5EE5A5UL

/* One flash word = 256 bit = 32 bytes = 8 x uint32_t; sector = 128 KB; user flash windows:
 * bank 1 at 0x08000000, bank 2 at 0x08100000 (CMSIS FLASH_BANK1_BASE / FLASH_BANK2_BASE). */
#define FLASH_WORD_BYTES 32U
#define FLASH_WORD_WORDS 8U
#define FLASH_SECTOR_BYTES 0x20000U

/* FLP-1. Opens the bank's CR with the two keys when CRx.LOCK = 1 (idempotent: already open ->
 * SPL_OK, nothing written). The key pair is written inside one PRIMASK critical section; PRIMASK
 * is restored as found. A key write to an already open register, a wrong or interrupted sequence
 * locks the register until the next system reset (no recovery): the first CRx read decides, so the
 * driver never rewrites the keys to an open register. ERR_HW: LOCK still 1 after the sequence
 * (keys were written; reset is the only recovery). A NMI / HardFault handler must not write FLASH
 * registers of the same bank while this runs. Caller: FLASH_Lock on every exit path. */
/* Level: PARAM[r] HW[r] */
SPL_Status FLASH_Unlock(FLASH_Bank bank);

/* FLP-2. Two steps with read-back (PG / SER / BER / SNB cleared while the register is open, then
 * LOCK set). BUSY: QW, BSY or WBNE set (a half-filled write buffer is not discarded silently: call
 * FLASH_StopOperation first). Already locked -> SPL_OK. ERR_HW: step 1 or step 2 read-back
 * mismatch (a write was ignored, or PG / SER / BER / SNB still set after the lock). */
/* Level: PARAM[r] HW[r] BUSY[r] */
SPL_Status FLASH_Lock(FLASH_Bank bank);

/* FLP-3. Reads SRx once and converts it to FLASH_OPF_* (all 12 flags; ECC and CRC result flags are
 * not reported). Pure read, ISR-safe. *flags is written only with SPL_OK. */
/* Level: PARAM[F,r] */
SPL_Status FLASH_GetOpFlags(FLASH_Bank bank, uint32_t *flags);

/* FLP-4. flags: non-empty subset of FLASH_OPF_CLEARABLE. Single CCRx write with only the requested
 * CLR bits, then one SRx read. BUSY: QW, BSY or WBNE set (clearing a flag of a running operation
 * could hide its error). HW (Q-020 2c, every level): a requested flag reads 1 again after the
 * clear (e.g. RDSERR / RDPERR of a read of a protected area that goes on: the Start / Poll gates
 * do not re-check those two). Recovery order: FLASH_StopOperation, then FLASH_ClearOpFlags. */
/* Level: PARAM[F,r] HW[r] BUSY[r] */
SPL_Status FLASH_ClearOpFlags(FLASH_Bank bank, uint32_t flags);

/* FLP-5. Erases one 128 KB sector (sector 0..7; xG parts have 4 sectors per bank). Order of the
 * checks: sector > 7 -> PARAM (every level, the SNB field is 3 bit; the field is also masked),
 * bank, STATE (LOCK = 1, D-cache on, PG = 1 i.e. a program phase is open, VTOR inside the sector:
 * provisional U-6), BUSY (QW / BSY / WBNE / CRC_BUSY), ERR_HW (an old error flag is set: clear it
 * with FLASH_ClearOpFlags first, provisional U-10; or invalid F_SIZE), sector below the bank's
 * sector count (PARAM, FULL). ERR_HW also when the CR write does not read back (locked; START not
 * written, SER / SNB cleared again). At FAST an xG sector 4..7 reaches SNB: the RM does not define
 * it (HW-100). SPL_OK means the erase started: poll with FLASH_PollOperation (up to 2 s x64). The
 * erase phase stays open (SER / SNB set): FLASH_StopOperation before programming or locking.
 * Irreversible. Not checked: write protection (WRPERR is reported by Poll), the code location. */
/* Level: PARAM[F,r] STATE[F] HW[r] BUSY[r] */
SPL_Status FLASH_EraseSectorStart(FLASH_Bank bank, uint32_t sector);

/* FLP-6. Erases a whole bank. key must equal FLASH_BANK_ERASE_KEY (every level; irreversible
 * operation key, classification awaits human approval, U-9). Otherwise as FLASH_EraseSectorStart
 * (no sector argument; VTOR inside the bank window -> STATE). A write protected sector in the bank
 * makes the hardware set WRPERR and erase nothing. No bank-erase time is given in DS12110: use the
 * mass-erase time as an upper bound (HW-090). Irreversible. */
/* Level: PARAM[r] STATE[F] HW[r] BUSY[r] */
SPL_Status FLASH_EraseBankStart(FLASH_Bank bank, uint32_t key);

/* FLP-7. Programs one flash word (32 bytes, 8 x uint32_t, PSIZE x64; provisional U-2) at address
 * (32 byte aligned, inside the user flash of its bank; the bank is taken from the address, see
 * FLASH_BankOfAddress). Order: PARAM (data NULL / alignment, address alignment and window), STATE
 * (LOCK = 1, D-cache on, SER / BER set i.e. an erase phase is open), BUSY, ERR_HW (as
 * FLASH_EraseSectorStart), then PARAM (address inside this device's bank size) and STATE (every
 * level, K-2: target word not erased, provisional U-3). The U-3 check READS the target at every
 * level (code review K-2: a plain check, not a SPL_REQUIRE; provisional, onay bekliyor): a
 * half-programmed word can raise a bus error and ECC flags, and the read can leave the target word
 * in the AXI read buffer (stale on the first verify read). Before the verify read, read another 32
 * byte word of the same bank (HW-089). Bank-2 target with bank 1 busy -> SPL_BUSY (K-1). ERR_HW
 * also when the CR write does not read back. The PG phase stays open (PG = 1) for the next word;
 * close it with FLASH_StopOperation. The 32 source bytes are copied to a local buffer before the
 * first flash write, so the source may be in flash (not in the bank being programmed, which must
 * not be read during the operation). All-ones data may start no operation: Poll then returns OK at
 * once (correct). Irreversible (bits 1 -> 0). Not checked at FAST: alignment, range. */
/* Level: PARAM[F] STATE[F,r] HW[r] BUSY[r] */
SPL_Status FLASH_ProgramFlashWordStart(uint32_t address, const uint32_t *data);

/* FLP-8. Pure read, ISR-safe, never writes. BUSY: QW, BSY or WBNE set; ERR_HW: an ERRORS flag is
 * set (BUSY wins; a stuck WBNE hides an error: read FLASH_GetOpFlags, OPEN-14); otherwise OK.
 * Known risk (HW-087): right after a Start the QW bit may not be up yet, so OK is not proof that
 * the operation ran: verify programmed data by reading it back. EOP is not looked at. */
/* Level: PARAM[r] HW[r] BUSY[r] */
SPL_Status FLASH_PollOperation(FLASH_Bank bank);

/* FLP-9. Closes the open phase: clears PG / SER / BER / SNB (PSIZE, IE and CRC_EN are kept) and
 * drops a half-filled write buffer. STATE: LOCK = 1 is refused (the bits cannot be written;
 * FLASH_Unlock first). BUSY: QW or BSY set (WBNE alone is allowed: this is the recovery path).
 * ERR_HW: the CR read-back still shows PG / SER / BER / SNB. Name provisional (OPEN-1). */
/* Level: PARAM[r] STATE[F] HW[r] BUSY[r] */
SPL_Status FLASH_StopOperation(FLASH_Bank bank);

/* Pure helper: user flash window of address (0x080xxxxx bank 1, 0x081xxxxx bank 2). No register
 * access, no size check (FLASH_ProgramFlashWordStart does that). Other window or NULL -> PARAM. */
/* Level: PARAM[F] */
SPL_Status FLASH_BankOfAddress(uint32_t address, FLASH_Bank *bank);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_FLASH_H */
