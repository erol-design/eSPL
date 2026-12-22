/* Embedded flash driver: latency, ECC status, size (Docs/v0.2_FLASH_CONTRACT.md) and, since v0.4B,
 * program / erase (Docs/v0.4B_FLASH_PROG_CONTRACT.md). No static state, no software waits (a CPU
 * read of a bank that is programming / erasing still stalls in hardware: see FLASH_GetSize). The
 * option bytes (OPTKEYR / OPTCR / OPTSR_* ...) and the flash CRC registers are never written. */
/* Library unit: spl_check.h link guard reference is produced here too (CHECK_LEVEL.md 3.2). */
#define SPL_LIBRARY_BUILD 1
#include "stm32h7_flash.h"
#include "stm32h7_rcc.h"
#include "stm32h7_rcc_up.h"

#define FLASH_MHZ(x) ((uint32_t)(x) * 1000000U)
#define FLASH_LATENCY_MAX 7U
#define FLASH_WRHF_MAX 3U
#define FLASH_FSIZE_1MB 0x0400U
#define FLASH_FSIZE_2MB 0x0800U

/* ---- v0.4B program / erase constants (RM0433 4.5.1, 4.9.2, 4.9.4, 4.9.5) ---- */
#define FLASH_KEY1 0x45670123UL /* RM0433 4.5.1; not in CMSIS */
#define FLASH_KEY2 0xCDEF89ABUL
#define FLASH_BANK1_ADDR ((uint32_t)FLASH_BANK1_BASE)
#define FLASH_BANK2_ADDR ((uint32_t)FLASH_BANK2_BASE)
#define FLASH_WINDOW_BYTES 0x00100000U /* one user flash window (1 MB), RM0433 Table 7 */
#define FLASH_SNB_MAX 7U
#define FLASH_SNB_FIELD_MASK 0x7U /* SNB [10:8] */
/* Numeric masks (RM0433 4.9.4 / 4.9.5); Tests/test_capability_cmsis.c compares every one with the
 * CMSIS bit fields. Plain constants keep MISRA 10.8 quiet (no cast of a composite CMSIS
 * expression). */
#define FLASH_M_LOCK 0x00000001U
#define FLASH_M_PG 0x00000002U
#define FLASH_M_SER 0x00000004U
#define FLASH_M_BER 0x00000008U
#define FLASH_M_PSIZE 0x00000030U /* PSIZE = 11: x64 (provisional U-2) */
#define FLASH_M_SNB 0x00000700U
#define FLASH_M_START 0x00000080U
#define FLASH_M_CRCBUSY 0x00000008U /* FLASH_SR.CRC_BUSY */
#define FLASH_M_TRIG 0x000000C0U    /* START | FW: always masked in a CR write */
#define FLASH_M_OPBITS 0x0000070EU  /* PG | SER | BER | SNB */
#define FLASH_M_BUSY 0x00000007U    /* QW | BSY | WBNE */
#define FLASH_M_QWBSY 0x00000005U   /* QW | BSY (Stop: WBNE alone is allowed) */
#define FLASH_M_ERRORS 0x006E0000U  /* WRPERR | PGSERR | STRBERR | INCERR | OPERR */

typedef struct
{
    uint32_t max_hz; /* inclusive upper bound of the row */
    uint8_t ws;
    uint8_t wrhf;
    uint8_t pad[2];
} FLASH_LatencyRow;

/* RM0433 Rev 9 Table 17 ("AXI Interface clock frequency vs VCORE range"), rows ]low; high]. */
static const FLASH_LatencyRow flash_vos3[] = {{FLASH_MHZ(45U), 0U, 0U, {0U, 0U}},
                                              {FLASH_MHZ(90U), 1U, 1U, {0U, 0U}},
                                              {FLASH_MHZ(135U), 2U, 1U, {0U, 0U}},
                                              {FLASH_MHZ(180U), 3U, 2U, {0U, 0U}},
                                              {FLASH_MHZ(225U), 4U, 2U, {0U, 0U}}};
static const FLASH_LatencyRow flash_vos2[] = {{FLASH_MHZ(55U), 0U, 0U, {0U, 0U}},
                                              {FLASH_MHZ(110U), 1U, 1U, {0U, 0U}},
                                              {FLASH_MHZ(165U), 2U, 1U, {0U, 0U}},
                                              {FLASH_MHZ(225U), 3U, 2U, {0U, 0U}}};
static const FLASH_LatencyRow flash_vos01[] = {
    {FLASH_MHZ(70U), 0U, 0U, {0U, 0U}},  {FLASH_MHZ(140U), 1U, 1U, {0U, 0U}},
    {FLASH_MHZ(185U), 2U, 1U, {0U, 0U}}, {FLASH_MHZ(210U), 2U, 2U, {0U, 0U}},
    {FLASH_MHZ(225U), 3U, 2U, {0U, 0U}}, {FLASH_MHZ(240U), 4U, 2U, {0U, 0U}}};

/* ---- v0.4B helpers. Pure ones (Tools/pure_checks.txt): bodies are plain register reads or
 * arithmetic, no write, no read with a side effect. ---- */

static volatile uint32_t *Flash_Cr(FLASH_Bank bank)
{
    return (bank == FLASH_BANK_1) ? &FLASH->CR1 : &FLASH->CR2;
}

static volatile uint32_t *Flash_Sr(FLASH_Bank bank)
{
    return (bank == FLASH_BANK_1) ? &FLASH->SR1 : &FLASH->SR2;
}

static volatile uint32_t *Flash_Ccr(FLASH_Bank bank)
{
    return (bank == FLASH_BANK_1) ? &FLASH->CCR1 : &FLASH->CCR2;
}

static volatile uint32_t *Flash_Keyr(FLASH_Bank bank)
{
    return (bank == FLASH_BANK_1) ? &FLASH->KEYR1 : &FLASH->KEYR2;
}

/* Code review K-3: a bank argument other than 1 / 2 must never select a register set: the
 * accessors above map every other value to bank 2, which would erase / program / unlock the wrong
 * bank. The guard is a plain check at every level in every API that takes a bank. */
static uint32_t Flash_BankBad(FLASH_Bank bank)
{
    return ((bank != FLASH_BANK_1) && (bank != FLASH_BANK_2)) ? 1U : 0U;
}

/* CRx / SRx value (read has no side effect). */
static uint32_t Flash_CrRd(FLASH_Bank bank)
{
    return *Flash_Cr(bank);
}

static uint32_t Flash_SrRd(FLASH_Bank bank)
{
    return *Flash_Sr(bank);
}

/* Q-020 2c: the clear APIs compare the read-back SRx with the CCRx mask they wrote; every CLR bit
 * sits at the position of its SR flag (RM0433 4.9.5 FLASH_SR / 4.9.6 FLASH_CCR). */
#if (FLASH_CCR_CLR_EOP != FLASH_SR_EOP) || (FLASH_CCR_CLR_WRPERR != FLASH_SR_WRPERR) ||            \
    (FLASH_CCR_CLR_PGSERR != FLASH_SR_PGSERR) || (FLASH_CCR_CLR_STRBERR != FLASH_SR_STRBERR) ||    \
    (FLASH_CCR_CLR_INCERR != FLASH_SR_INCERR) || (FLASH_CCR_CLR_OPERR != FLASH_SR_OPERR) ||        \
    (FLASH_CCR_CLR_RDPERR != FLASH_SR_RDPERR) || (FLASH_CCR_CLR_RDSERR != FLASH_SR_RDSERR) ||      \
    (FLASH_CCR_CLR_SNECCERR != FLASH_SR_SNECCERR) || (FLASH_CCR_CLR_DBECCERR != FLASH_SR_DBECCERR)
#error "FLASH_CCR CLR bits must sit at the FLASH_SR flag positions"
#endif

/* 1 / 2 = user flash window of address (bank 1 / bank 2), 0 = outside both 1 MB windows. */
static uint32_t Flash_Window(uint32_t address)
{
    if ((address >= FLASH_BANK1_ADDR) && (address < (FLASH_BANK1_ADDR + FLASH_WINDOW_BYTES)))
    {
        return 1U;
    }
    if ((address >= FLASH_BANK2_ADDR) && (address < (FLASH_BANK2_ADDR + FLASH_WINDOW_BYTES)))
    {
        return 2U;
    }
    return 0U;
}

/* Bank of an address without any validation (FAST uses it on unchecked input). */
static FLASH_Bank Flash_BankOf(uint32_t address)
{
    return (address >= FLASH_BANK2_ADDR) ? FLASH_BANK_2 : FLASH_BANK_1;
}

static uint32_t Flash_Base(FLASH_Bank bank)
{
    return (bank == FLASH_BANK_1) ? FLASH_BANK1_ADDR : FLASH_BANK2_ADDR;
}

/* Sector count of a bank (xI 8, xG 4) from the bank size. */
static uint32_t Flash_Sectors(uint32_t bank_bytes)
{
    return bank_bytes / FLASH_SECTOR_BYTES;
}

/* 1 when the whole 32 byte word at address lies inside the bank_bytes of its user flash window. */
static uint32_t Flash_InUser(uint32_t address, uint32_t bank_bytes)
{
    uint32_t win = Flash_Window(address);

    if (win == 0U)
    {
        return 0U;
    }
    return ((address - Flash_Base(Flash_BankOf(address))) <= (bank_bytes - FLASH_WORD_BYTES)) ? 1U
                                                                                              : 0U;
}

/* 1 when SCB->VTOR lies in [lo, lo + len). */
static uint32_t Flash_VtorIn(uint32_t lo, uint32_t len)
{
    uint32_t v = SCB->VTOR;

    return ((v >= lo) && ((v - lo) < len)) ? 1U : 0U;
}

/* 1 when the 32 bytes at address read all-ones (erased). A read: may set an ECC flag or raise a
 * bus error on a half-programmed word (contract "Hedef silinmis denetimi", provisional U-3). */
static uint32_t Flash_WordErased(uint32_t address)
{
    const volatile uint32_t *p = (const volatile uint32_t *)(uintptr_t)address;
    uint32_t i;

    for (i = 0U; i < FLASH_WORD_WORDS; i++)
    {
        if (p[i] != 0xFFFFFFFFU)
        {
            return 0U;
        }
    }
    return 1U;
}

SPL_Status FLASH_CalcLatency(uint32_t aclk_hz, PWR_Vos vos, uint32_t *latency, uint32_t *wrhighfreq)
{
    const FLASH_LatencyRow *t;
    uint32_t n;
    uint32_t i;

    SPL_REQUIRE(latency != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(wrhighfreq != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(aclk_hz != 0U, SPL_ERR_PARAM);
    switch (vos)
    {
    case PWR_VOS0:
        t = flash_vos01;
        n = 6U;
        break;
    case PWR_VOS1:
        t = flash_vos01;
        n = 5U; /* no 4 WS row in VOS1 */
        break;
    case PWR_VOS2:
        t = flash_vos2;
        n = 4U;
        break;
    case PWR_VOS3:
        t = flash_vos3;
        n = 5U;
        break;
    default:
        return SPL_ERR_PARAM;
    }
    for (i = 0U; i < n; i++)
    {
        if (aclk_hz <= t[i].max_hz)
        {
            *latency = t[i].ws;
            *wrhighfreq = t[i].wrhf;
            return SPL_OK;
        }
    }
    return SPL_ERR_PARAM; /* above Table 17 for this scale */
}

SPL_Status FLASH_GetLatency(uint32_t *latency, uint32_t *wrhighfreq)
{
    uint32_t acr;

    SPL_REQUIRE(latency != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(wrhighfreq != NULL, SPL_ERR_PARAM);
    acr = FLASH->ACR;
    if ((acr & FLASH_ACR_LATENCY) > FLASH_LATENCY_MAX)
    {
        return SPL_ERR_HW; /* 8..15 undefined in RM0433 4.9.1 (FL-A2) */
    }
    *latency = acr & FLASH_ACR_LATENCY;
    *wrhighfreq = (acr & FLASH_ACR_WRHIGHFREQ) >> FLASH_ACR_WRHIGHFREQ_Pos;
    return SPL_OK;
}

SPL_Status FLASH_SetLatency(uint32_t latency, uint32_t wrhighfreq, uint32_t hse_hz)
{
    uint32_t cur_lat;
    uint32_t cur_wrhf;
    uint32_t ws;
    uint32_t code;
    uint32_t value;
    RCC_ClocksTypeDef c;
    PWR_VosStatus vs;
    SPL_Status st;

    SPL_REQUIRE(latency <= FLASH_LATENCY_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE(wrhighfreq <= FLASH_WRHF_MAX, SPL_ERR_PARAM);
    if (((Flash_SrRd(FLASH_BANK_1) | Flash_SrRd(FLASH_BANK_2)) & FLASH_M_BUSY) != 0U)
    {
        /* R, every level (v0.4B, provisional U-8): WRHIGHFREQ must not change while a program /
         * erase runs (RM0433 4.3.9 Caution); LATENCY is included by design choice. */
        return SPL_BUSY;
    }
    value = FLASH->ACR; /* raw: an undefined LATENCY 8..15 still counts as "higher" */
    cur_lat = value & FLASH_ACR_LATENCY;
    cur_wrhf = (value & FLASH_ACR_WRHIGHFREQ) >> FLASH_ACR_WRHIGHFREQ_Pos;
    if ((latency < cur_lat) || (wrhighfreq < cur_wrhf))
    {
        /* Lowering: must still cover the current AXI clock at the current scale; the clock is rounded up so a clock
         * a fraction of 1 Hz above a Table 17 cell is judged by the next cell (M460-015 propagation, Q-014). */
        st = Rcc_GetClocksUp(hse_hz, &c);
        if (st != SPL_OK)
        {
            return st;
        }
        st = PWR_GetVoltageScaling(&vs);
        if (st != SPL_OK)
        {
            return st;
        }
        if ((vs.vos_ready == 0U) || (vs.act_vos_ready == 0U))
        {
            return SPL_BUSY;
        }
        if (FLASH_CalcLatency(c.hclk_hz, vs.vos, &ws, &code) != SPL_OK)
        {
            ws = FLASH_LATENCY_MAX; /* outside Table 17: only the maximum is safe */
            code = FLASH_WRHF_MAX;
        }
        SPL_REQUIRE(latency >= ws, SPL_ERR_STATE);
        SPL_REQUIRE(wrhighfreq >= code, SPL_ERR_STATE);
    }
    value = latency | (wrhighfreq << FLASH_ACR_WRHIGHFREQ_Pos);
    FLASH->ACR = value;
    if ((FLASH->ACR & (FLASH_ACR_LATENCY | FLASH_ACR_WRHIGHFREQ)) != value)
    {
        return SPL_ERR_HW; /* RM0433 4.3.8 step 2: read back */
    }
    return SPL_OK;
}

SPL_Status FLASH_GetSize(uint32_t *total_bytes, uint32_t *bank_bytes)
{
    uint32_t fsize;

    SPL_REQUIRE(total_bytes != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(bank_bytes != NULL, SPL_ERR_PARAM);
    /* RM0433 61.2: 16-bit factory word in KB. CMSIS FLASH_SIZE is not used (HW-006). */
    fsize = *(volatile const uint16_t *)FLASH_SIZE_DATA_REGISTER;
    if ((fsize != FLASH_FSIZE_1MB) && (fsize != FLASH_FSIZE_2MB))
    {
        return SPL_ERR_HW;
    }
    *total_bytes = fsize * 1024U;
    *bank_bytes = (fsize * 1024U) / 2U;
    return SPL_OK;
}

SPL_Status FLASH_GetEccStatus(FLASH_Bank bank, FLASH_EccStatus *st)
{
    uint32_t sr;
    uint32_t fa;

    if (Flash_BankBad(bank) != 0U)
    {
        return SPL_ERR_PARAM; /* every level (code review K-3) */
    }
    SPL_REQUIRE(st != NULL, SPL_ERR_PARAM);
    /* ERRATA ES0392 2.2.6: address only from FLASH_ECC_FAxR; SCB->BFAR is never used. */
    if (bank == FLASH_BANK_1)
    {
        sr = FLASH->SR1;
        fa = FLASH->ECC_FA1;
    }
    else
    {
        sr = FLASH->SR2;
        fa = FLASH->ECC_FA2;
    }
    st->single_corrected = ((sr & FLASH_SR_SNECCERR) != 0U) ? 1U : 0U;
    st->double_detected = ((sr & FLASH_SR_DBECCERR) != 0U) ? 1U : 0U;
    st->fail_word = fa & FLASH_ECC_FA_FAIL_ECC_ADDR;
    st->fail_offset = st->fail_word * 32U;
    return SPL_OK;
}

SPL_Status FLASH_ClearEccFlags(FLASH_Bank bank, uint32_t flags)
{
    uint32_t mask = 0U;
    uint32_t sr;

    if (Flash_BankBad(bank) != 0U)
    {
        return SPL_ERR_PARAM; /* every level (code review K-3) */
    }
    SPL_REQUIRE(flags != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((flags & ~(FLASH_ECC_SINGLE | FLASH_ECC_DOUBLE)) == 0U, SPL_ERR_PARAM);
    if ((flags & FLASH_ECC_SINGLE) != 0U)
    {
        mask |= FLASH_CCR_CLR_SNECCERR;
    }
    if ((flags & FLASH_ECC_DOUBLE) != 0U)
    {
        mask |= FLASH_CCR_CLR_DBECCERR;
    }
    /* Clear port: only the requested CLR bits, no read-back value written; then read SR. Q-020 2c
     * (every level): a requested flag that reads 1 again (a new ECC error, e.g. a word read again)
     * is ERR_HW, not a false OK. */
    if (bank == FLASH_BANK_1)
    {
        FLASH->CCR1 = mask;
        sr = FLASH->SR1;
    }
    else
    {
        FLASH->CCR2 = mask;
        sr = FLASH->SR2;
    }
    return ((sr & mask) != 0U) ? SPL_ERR_HW : SPL_OK;
}

/* ======================= v0.4B program / erase (Docs/v0.4B_FLASH_PROG_CONTRACT.md) =============
 * Check classes (METHOD 1.11): bank / address / sector / data validations and the STATE rules
 * (LOCK, D-cache, phase) are SPL_REQUIRE (V, FULL only). Hardware outcomes (QW / BSY / WBNE, error
 * flags, CRC_BUSY, F_SIZE, every CR read-back, ECC, the unlock result) are plain if + return at
 * every level. The SNB field mask, the sector > 7 range and the bank erase key are plain at every
 * level (they keep a wrong sector or bank from being erased; classification awaits approval, U-9).
 * Every check happens before the first write; the documented exceptions are the CR read-back
 * failures (CR already written, then cleared) and FLASH_Unlock / FLASH_Lock results.
 * The CR is always written as (read value without START / FW) | wanted bits: a trigger bit is never
 * written back. */

SPL_Status FLASH_BankOfAddress(uint32_t address, FLASH_Bank *bank)
{
    SPL_REQUIRE(bank != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Flash_Window(address) != 0U, SPL_ERR_PARAM);
    *bank = Flash_BankOf(address);
    return SPL_OK;
}

/* Code review K-1: F_SIZE (0x1FF1E880) is bank-1 system flash (RM0433 Table 19). A read of a bank
 * that is programming or erasing waits for the operation (RM 4.3.3 / 4.3.7: one operation per
 * bank, read-while-write only across banks), so FLASH_GetSize would stall the CPU for up to
 * seconds when a bank-2 operation is started while bank 1 is busy. Result (every level): bank 2
 * Start API with a busy bank 1 -> SPL_BUSY before F_SIZE is read. Start the bank-2 operation first
 * (bank 1 idle, F_SIZE reads at once), then the bank-1 one (bank 1 is idle, bank 2 busy does not
 * delay a bank-1 read): both banks still run in parallel. */
static SPL_Status Flash_StartSize(FLASH_Bank bank, uint32_t *total_bytes, uint32_t *bank_bytes)
{
    if ((bank == FLASH_BANK_2) && ((Flash_SrRd(FLASH_BANK_1) & FLASH_M_BUSY) != 0U))
    {
        return SPL_BUSY;
    }
    return (FLASH_GetSize(total_bytes, bank_bytes) == SPL_OK) ? SPL_OK : SPL_ERR_HW;
}

SPL_Status FLASH_Unlock(FLASH_Bank bank)
{
    uint32_t primask;
    volatile uint32_t *keyr;

    if (Flash_BankBad(bank) != 0U)
    {
        return SPL_ERR_PARAM; /* every level (code review K-3) */
    }
    keyr = Flash_Keyr(bank);
    /* Code review D-1: the LOCK decision and the key sequence are one critical section: another
     * context opening the bank in between would make the keys land on an open register and lock
     * it until reset (RM0433 4.5.1). */
    primask = __get_PRIMASK();
    __disable_irq();
    if ((Flash_CrRd(bank) & FLASH_M_LOCK) == 0U)
    {
        if (primask == 0U)
        {
            __enable_irq();
        }
        return SPL_OK; /* already open: a second key sequence would lock it until reset */
    }
    *keyr = (uint32_t)FLASH_KEY1;
    *keyr = (uint32_t)FLASH_KEY2;
    if (primask == 0U)
    {
        __enable_irq();
    }
    if ((Flash_CrRd(bank) & FLASH_M_LOCK) != 0U)
    {
        return SPL_ERR_HW; /* wrong earlier sequence: locked until reset (RM0433 4.5.1) */
    }
    return SPL_OK;
}

SPL_Status FLASH_Lock(FLASH_Bank bank)
{
    volatile uint32_t *crp;
    uint32_t cr;

    if (Flash_BankBad(bank) != 0U)
    {
        return SPL_ERR_PARAM; /* every level (code review K-3) */
    }
    if ((Flash_SrRd(bank) & FLASH_M_BUSY) != 0U)
    {
        return SPL_BUSY;
    }
    crp = Flash_Cr(bank);
    cr = *crp;
    if ((cr & FLASH_M_LOCK) != 0U)
    {
        return SPL_OK;
    }
    /* Step 1 (O-1): clear the phase bits while the register is open, then read them back. */
    *crp = cr & ~(FLASH_M_TRIG | FLASH_M_OPBITS);
    __DSB();
    if ((*crp & FLASH_M_OPBITS) != 0U)
    {
        return SPL_ERR_HW;
    }
    /* Step 2: set LOCK only, then read back LOCK and the phase bits. */
    *crp = (*crp & ~FLASH_M_TRIG) | FLASH_M_LOCK;
    __DSB();
    cr = *crp;
    if ((cr & FLASH_M_LOCK) == 0U)
    {
        return SPL_ERR_HW;
    }
    if ((cr & FLASH_M_OPBITS) != 0U)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status FLASH_GetOpFlags(FLASH_Bank bank, uint32_t *flags)
{
    uint32_t sr;
    uint32_t f = 0U;

    if (Flash_BankBad(bank) != 0U)
    {
        return SPL_ERR_PARAM; /* every level (code review K-3) */
    }
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    sr = Flash_SrRd(bank);
    if ((sr & FLASH_SR_EOP) != 0U)
    {
        f |= FLASH_OPF_EOP;
    }
    if ((sr & FLASH_SR_WRPERR) != 0U)
    {
        f |= FLASH_OPF_WRPERR;
    }
    if ((sr & FLASH_SR_PGSERR) != 0U)
    {
        f |= FLASH_OPF_PGSERR;
    }
    if ((sr & FLASH_SR_STRBERR) != 0U)
    {
        f |= FLASH_OPF_STRBERR;
    }
    if ((sr & FLASH_SR_INCERR) != 0U)
    {
        f |= FLASH_OPF_INCERR;
    }
    if ((sr & FLASH_SR_OPERR) != 0U)
    {
        f |= FLASH_OPF_OPERR;
    }
    if ((sr & FLASH_SR_RDPERR) != 0U)
    {
        f |= FLASH_OPF_RDPERR;
    }
    if ((sr & FLASH_SR_RDSERR) != 0U)
    {
        f |= FLASH_OPF_RDSERR;
    }
    if ((sr & FLASH_SR_BSY) != 0U)
    {
        f |= FLASH_OPF_BSY;
    }
    if ((sr & FLASH_SR_WBNE) != 0U)
    {
        f |= FLASH_OPF_WBNE;
    }
    if ((sr & FLASH_SR_QW) != 0U)
    {
        f |= FLASH_OPF_QW;
    }
    if ((sr & FLASH_SR_CRC_BUSY) != 0U)
    {
        f |= FLASH_OPF_CRC_BUSY;
    }
    *flags = f;
    return SPL_OK;
}

SPL_Status FLASH_ClearOpFlags(FLASH_Bank bank, uint32_t flags)
{
    uint32_t mask = 0U;

    if (Flash_BankBad(bank) != 0U)
    {
        return SPL_ERR_PARAM; /* every level (code review K-3) */
    }
    SPL_REQUIRE(flags != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((flags & ~FLASH_OPF_CLEARABLE) == 0U, SPL_ERR_PARAM);
    if ((Flash_SrRd(bank) & FLASH_M_BUSY) != 0U)
    {
        return SPL_BUSY; /* R: clearing a running operation flag could hide its error */
    }
    if ((flags & FLASH_OPF_EOP) != 0U)
    {
        mask |= (uint32_t)FLASH_CCR_CLR_EOP;
    }
    if ((flags & FLASH_OPF_WRPERR) != 0U)
    {
        mask |= (uint32_t)FLASH_CCR_CLR_WRPERR;
    }
    if ((flags & FLASH_OPF_PGSERR) != 0U)
    {
        mask |= (uint32_t)FLASH_CCR_CLR_PGSERR;
    }
    if ((flags & FLASH_OPF_STRBERR) != 0U)
    {
        mask |= (uint32_t)FLASH_CCR_CLR_STRBERR;
    }
    if ((flags & FLASH_OPF_INCERR) != 0U)
    {
        mask |= (uint32_t)FLASH_CCR_CLR_INCERR;
    }
    if ((flags & FLASH_OPF_OPERR) != 0U)
    {
        mask |= (uint32_t)FLASH_CCR_CLR_OPERR;
    }
    if ((flags & FLASH_OPF_RDPERR) != 0U)
    {
        mask |= (uint32_t)FLASH_CCR_CLR_RDPERR;
    }
    if ((flags & FLASH_OPF_RDSERR) != 0U)
    {
        mask |= (uint32_t)FLASH_CCR_CLR_RDSERR;
    }
    /* Clear port: only the requested CLR bits, no read-back value written; then read SR (1.7).
     * Q-020 2c (every level): a requested flag that reads 1 again is ERR_HW, not a false OK
     * (RDPERR / RDSERR are not re-checked by the Start / Poll gates). */
    *Flash_Ccr(bank) = mask;
    return ((Flash_SrRd(bank) & mask) != 0U) ? SPL_ERR_HW : SPL_OK;
}

SPL_Status FLASH_EraseSectorStart(FLASH_Bank bank, uint32_t sector)
{
    volatile uint32_t *crp;
    uint32_t sr;
    uint32_t cfg;
    uint32_t expect;
    uint32_t total_bytes;
    uint32_t bank_bytes;
    SPL_Status st;

    if (Flash_BankBad(bank) != 0U)
    {
        return SPL_ERR_PARAM; /* every level (code review K-3), before anything selects a bank */
    }
    if (sector > FLASH_SNB_MAX)
    {
        return SPL_ERR_PARAM; /* every level: SNB is 3 bit (provisional U-9 vii) */
    }
    SPL_REQUIRE((Flash_CrRd(bank) & FLASH_M_LOCK) == 0U, SPL_ERR_STATE);
    SPL_REQUIRE((SCB->CCR & SCB_CCR_DC_Msk) == 0U, SPL_ERR_STATE); /* C-1 */
    SPL_REQUIRE((Flash_CrRd(bank) & FLASH_M_PG) == 0U, SPL_ERR_STATE);
    /* provisional U-6: the vector table must not sit in the sector being erased */
    SPL_REQUIRE(
        Flash_VtorIn(Flash_Base(bank) + (sector * FLASH_SECTOR_BYTES), FLASH_SECTOR_BYTES) == 0U,
        SPL_ERR_STATE);
    sr = Flash_SrRd(bank);
    if ((sr & FLASH_M_BUSY) != 0U)
    {
        return SPL_BUSY;
    }
    if ((sr & FLASH_M_CRCBUSY) != 0U)
    {
        return SPL_BUSY; /* conservative: the RM is silent on a CRC / erase overlap (OPEN-6) */
    }
    if ((sr & FLASH_M_ERRORS) != 0U)
    {
        return SPL_ERR_HW; /* old error flag: FLASH_ClearOpFlags first (provisional U-10) */
    }
    st = Flash_StartSize(bank, &total_bytes, &bank_bytes);
    if (st != SPL_OK)
    {
        return st;
    }
    SPL_REQUIRE(sector < Flash_Sectors(bank_bytes), SPL_ERR_PARAM);
    *Flash_Ccr(bank) = (uint32_t)FLASH_CCR_CLR_EOP;
    (void)Flash_SrRd(bank);
    crp = Flash_Cr(bank);
    expect = FLASH_M_SER | ((sector & FLASH_SNB_FIELD_MASK) << FLASH_CR_SNB_Pos) | FLASH_M_PSIZE;
    cfg = (*crp & ~(FLASH_M_TRIG | FLASH_M_OPBITS | FLASH_M_PSIZE)) | expect;
    *crp = cfg;
    if ((*crp & (FLASH_M_OPBITS | FLASH_M_PSIZE)) != expect)
    {
        *crp = *crp & ~(FLASH_M_TRIG | FLASH_M_OPBITS); /* write ignored (locked): undo */
        return SPL_ERR_HW;
    }
    *crp = cfg | FLASH_M_START;
    __DSB();
    return SPL_OK;
}

SPL_Status FLASH_EraseBankStart(FLASH_Bank bank, uint32_t key)
{
    volatile uint32_t *crp;
    uint32_t sr;
    uint32_t cfg;
    uint32_t expect;
    uint32_t total_bytes;
    uint32_t bank_bytes;
    SPL_Status st;

    if (key != FLASH_BANK_ERASE_KEY)
    {
        return SPL_ERR_PARAM; /* K: irreversible operation key, every level */
    }
    if (Flash_BankBad(bank) != 0U)
    {
        return SPL_ERR_PARAM; /* every level (code review K-3): the key alone does not pick the bank
                               */
    }
    SPL_REQUIRE((Flash_CrRd(bank) & FLASH_M_LOCK) == 0U, SPL_ERR_STATE);
    SPL_REQUIRE((SCB->CCR & SCB_CCR_DC_Msk) == 0U, SPL_ERR_STATE); /* C-1 */
    SPL_REQUIRE((Flash_CrRd(bank) & FLASH_M_PG) == 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Flash_VtorIn(Flash_Base(bank), FLASH_WINDOW_BYTES) == 0U, SPL_ERR_STATE);
    sr = Flash_SrRd(bank);
    if ((sr & FLASH_M_BUSY) != 0U)
    {
        return SPL_BUSY;
    }
    if ((sr & FLASH_M_CRCBUSY) != 0U)
    {
        return SPL_BUSY;
    }
    if ((sr & FLASH_M_ERRORS) != 0U)
    {
        return SPL_ERR_HW;
    }
    st = Flash_StartSize(bank, &total_bytes, &bank_bytes);
    if (st != SPL_OK)
    {
        return st;
    }
    *Flash_Ccr(bank) = (uint32_t)FLASH_CCR_CLR_EOP;
    (void)Flash_SrRd(bank);
    crp = Flash_Cr(bank);
    expect = FLASH_M_BER | FLASH_M_PSIZE;
    cfg = (*crp & ~(FLASH_M_TRIG | FLASH_M_OPBITS | FLASH_M_PSIZE)) | expect;
    *crp = cfg;
    if ((*crp & (FLASH_M_OPBITS | FLASH_M_PSIZE)) != expect)
    {
        *crp = *crp & ~(FLASH_M_TRIG | FLASH_M_OPBITS);
        return SPL_ERR_HW;
    }
    *crp = cfg | FLASH_M_START;
    __DSB();
    return SPL_OK;
}

SPL_Status FLASH_ProgramFlashWordStart(uint32_t address, const uint32_t *data)
{
    volatile uint32_t *crp;
    volatile uint32_t *dst;
    FLASH_Bank bank;
    uint32_t w[FLASH_WORD_WORDS];
    uint32_t sr;
    uint32_t cfg;
    uint32_t expect;
    uint32_t total_bytes;
    uint32_t bank_bytes;
    SPL_Status st;
    uint32_t i;

    SPL_REQUIRE(data != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((((uintptr_t)data) % 4U) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((address % FLASH_WORD_BYTES) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Flash_Window(address) != 0U, SPL_ERR_PARAM);
    bank = Flash_BankOf(address);
    SPL_REQUIRE((Flash_CrRd(bank) & FLASH_M_LOCK) == 0U, SPL_ERR_STATE);
    SPL_REQUIRE((SCB->CCR & SCB_CCR_DC_Msk) == 0U, SPL_ERR_STATE); /* C-1 */
    SPL_REQUIRE((Flash_CrRd(bank) & (FLASH_M_SER | FLASH_M_BER)) == 0U, SPL_ERR_STATE);
    sr = Flash_SrRd(bank);
    if ((sr & FLASH_M_BUSY) != 0U)
    {
        return SPL_BUSY;
    }
    if ((sr & FLASH_M_CRCBUSY) != 0U)
    {
        return SPL_BUSY;
    }
    if ((sr & FLASH_M_ERRORS) != 0U)
    {
        return SPL_ERR_HW;
    }
    st = Flash_StartSize(bank, &total_bytes, &bank_bytes);
    if (st != SPL_OK)
    {
        return st;
    }
    SPL_REQUIRE(Flash_InUser(address, bank_bytes) != 0U, SPL_ERR_PARAM);
    /* provisional U-3 (changed by code review K-2, onay bekliyor): programming a word that is not
     * erased leaves an inconsistent ECC code. The check reads flash (a half-programmed word can
     * raise ECC flags or a bus error, and the read fills the flash read buffer, HW-089), which
     * must not sit inside SPL_REQUIRE (impure condition: FULL read, FAST no read). It is therefore
     * a plain check at every level: both levels read the same word and behave the same. It is
     * kept (not removed): dropping it would loosen the only guard against a silent ECC fault. */
    if (Flash_WordErased(address) == 0U)
    {
        return SPL_ERR_STATE;
    }
    for (i = 0U; i < FLASH_WORD_WORDS; i++)
    {
        w[i] = data[i]; /* local copy: the source may be flash of the same bank (TD-5) */
    }
    *Flash_Ccr(bank) = (uint32_t)FLASH_CCR_CLR_EOP;
    (void)Flash_SrRd(bank);
    crp = Flash_Cr(bank);
    expect = FLASH_M_PG | FLASH_M_PSIZE;
    cfg =
        (*crp & ~(FLASH_M_TRIG | FLASH_M_SER | FLASH_M_BER | FLASH_M_SNB | FLASH_M_PSIZE)) | expect;
    *crp = cfg;
    if ((*crp & (FLASH_M_OPBITS | FLASH_M_PSIZE)) != expect)
    {
        *crp = *crp & ~(FLASH_M_TRIG | FLASH_M_OPBITS);
        return SPL_ERR_HW;
    }
    __DSB(); /* the CR write (device) must be visible before the first flash write (normal) */
    dst = (volatile uint32_t *)(uintptr_t)address;
    for (i = 0U; i < FLASH_WORD_WORDS; i++)
    {
        dst[i] = w[i];
    }
    __DSB(); /* all 8 writes left the CPU before a Poll can read SR */
    (void)Flash_SrRd(bank);
    return SPL_OK;
}

SPL_Status FLASH_PollOperation(FLASH_Bank bank)
{
    uint32_t sr;

    if (Flash_BankBad(bank) != 0U)
    {
        return SPL_ERR_PARAM; /* every level (code review K-3) */
    }
    sr = Flash_SrRd(bank);
    if ((sr & FLASH_M_BUSY) != 0U)
    {
        return SPL_BUSY;
    }
    if ((sr & FLASH_M_ERRORS) != 0U)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK; /* provisional U-11: EOP is not part of the criterion */
}

SPL_Status FLASH_StopOperation(FLASH_Bank bank)
{
    volatile uint32_t *crp;

    if (Flash_BankBad(bank) != 0U)
    {
        return SPL_ERR_PARAM; /* every level (code review K-3) */
    }
    SPL_REQUIRE((Flash_CrRd(bank) & FLASH_M_LOCK) == 0U, SPL_ERR_STATE);
    if ((Flash_SrRd(bank) & FLASH_M_QWBSY) != 0U)
    {
        return SPL_BUSY; /* WBNE alone is allowed: this is the recovery path for a half buffer */
    }
    crp = Flash_Cr(bank);
    *crp = *crp & ~(FLASH_M_TRIG | FLASH_M_OPBITS);
    __DSB();
    if ((*crp & FLASH_M_OPBITS) != 0U)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}
