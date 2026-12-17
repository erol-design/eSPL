/* SPDX-License-Identifier: MIT */
/* FLASH_DataLog: an append-only record log in the last flash page of the device. Each record is
 * one 64-bit double word (high word = sequence number, low word = value), programmed with one
 * double-word operation and never rewritten; a 2 KB page holds 256 records (4 KB: 512). At
 * start-up the page is scanned: records are written in slot order, so the newest record is the
 * last programmed slot before the first erased one; a programmed slot after an erased one means
 * the page holds something else, and it is erased (printed). One record is appended per start
 * (value = 0xB0070000 + number of records seen). A short press of B1 appends one record (value =
 * Ex_Millis), a press longer than 1 s fills the rest of the page, so the next append shows the
 * wrap: the page is erased and the log restarts at slot 0 with the sequence number continuing.
 *
 * Page choice: the last page of the device from FLASH_GetGeometry (page pages_per_bank - 1):
 *   NUCLEO-G431RB 128 KB single bank: page 63 at 0x0801F800 (2 KB);
 *   NUCLEO-G474RE DBANK = 1 (factory): bank 2 page 127 at 0x0807F800 (2 KB); DBANK = 0: page 127
 *   at 0x0807F000 (4 KB). In dual-bank mode bank 2 always starts at 0x08040000 (RM0440 Table 7),
 *   also on 256 / 128 KB parts, so the address is not "end of flash - page" there.
 * The image (10..30 KB from 0x08000000) must end below the page: the example reads the image end
 * from the linker (GNU ld: _sidata + size of .data; Arm Compiler: Load$$LR$$LR_1$$Limit of the
 * --ro-base layout of the Keil projects) and refuses to run otherwise. It also refuses an active
 * bank swap (SYSCFG FB_MODE = 1: physical bank 2 is then mapped at 0x08000000 and holds the
 * running code). A product reserves the log pages in its linker script instead.
 * Dual bank: the code runs from bank 1 while bank 2 is erased (read-while-write, no CPU stall).
 * Single bank: the CPU stalls while the page is erased (up to about 40 ms, SysTick is late).
 *
 * ERRATA ES0430 2.2.2 (dual bank, DBANK = 1): program / erase with the data cache on is refused by
 * the driver; the sequence is ConfigAccelerator(p, i, 0) -> operation -> ConfigAccelerator(p, 0,
 * 0) -> ResetCaches -> ConfigAccelerator(p, i, 1). RM0440 "Programming and caches": a
 * program updates the cache, an erase does not: the caches are flushed after every erase (also on
 * single bank), before the erased page is scanned again. Prefetch stays 0 (reset value, 16 MHz
 * HSI16, 0 wait states); the driver has no getter, so the accelerator state is set explicitly at
 * start.
 *
 * Shows: geometry query instead of a fixed address; error flags read and printed before they are
 * cleared; unlock -> start -> bounded FLASH_PollOperation -> FLASH_EndOperation -> lock (no driver
 * waits), with FLASH_EndOperation / FLASH_Lock also on the error path before the stop (driver
 * caller duty CCL-2 FL-03a); read-back verify of every record (device-layer duty); a sequence
 * number that is never 0xFFFFFFFF, so no record looks erased.
 * Limits of this simple scheme: a power loss during the erase loses the whole history (a product
 * log uses two pages and erases the older one); a power loss during a program can leave a double
 * word with an ECC error whose read in the start-up scan raises the NMI (the startup NMI_Handler
 * loops; a product reads FLASH_GetEcc / FLASH_ClearEcc in its NMI_Handler, and per ES0431 2.2.2 /
 * ES0430 2.2.3 erases such a page again before trusting ECCR); each wrap costs one of the 10 000
 * erase cycles of the page. */
#include "ex_board.h"

#define ERASED_WORD 0xFFFFFFFFUL
#define BANK2_BASE 0x08040000UL /* RM0440 Table 7, dual-bank mode */
#define ERASE_TIMEOUT_MS 100U   /* tERASE up to ~40 ms (datasheet) */
#define PROGRAM_TIMEOUT_MS 5U   /* ~90 us per double word; >= 2 ticks of margin */
#define DEBOUNCE_MS 30U
#define LONG_PRESS_MS 1000U
#define BOOT_TAG 0xB0070000UL

#if defined(__ARMCC_VERSION)
/* Arm linker, --ro-base layout without scatter file (Keil projects): end of load region LR_1 =
 * code + RO data + RW initial values. */
extern const char Load$$LR$$LR_1$$Limit[];
static uint32_t ImageEnd(void)
{
    return (uint32_t)Load$$LR$$LR_1$$Limit;
}
#else
/* GNU ld script of the examples: .data initial values are the last bytes in flash. */
extern const char _sidata[];
extern const char _sdata[];
extern const char _edata[];
static uint32_t ImageEnd(void)
{
    return (uint32_t)_sidata + ((uint32_t)_edata - (uint32_t)_sdata);
}
#endif

typedef struct
{
    uint32_t bank;
    uint32_t page;
    uint32_t address;
    uint32_t slots;    /* page size / 8 */
    uint8_t dual;      /* 1: DBANK = 1, ES0430 2.2.2 cache sequence */
    uint32_t used;     /* programmed slots 0 .. used - 1 */
    uint32_t next_seq; /* sequence number of the next record */
} LogTypeDef;

static uint32_t SlotWord(const LogTypeDef *log, uint32_t slot, uint32_t high)
{
    return *(const volatile uint32_t *)(log->address + (slot * 8U) + ((high != 0U) ? 4U : 0U));
}

/* Error path inside an unlocked sequence: show the flags, end the operation and lock (best
 * effort, results printed), then stop. The error itself is never cleared or retried here. */
static void FlashFail(SPL_Status status, uint32_t line)
{
    uint32_t flags = 0U;

    (void)FLASH_GetFlags(&flags);
    Ex_Print("flash error, FLASH_SR ");
    Ex_PrintHex(flags);
    Ex_Print("; EndOperation ");
    Ex_PrintU32((uint32_t)FLASH_EndOperation());
    Ex_Print(", Lock ");
    Ex_PrintU32((uint32_t)FLASH_Lock());
    Ex_Print("\r\n");
    Ex_Fatal(status, line);
}

#define FL_CHECK(call)                                                                             \
    do                                                                                             \
    {                                                                                              \
        SPL_Status fl_s_ = (call);                                                                 \
        if (fl_s_ != SPL_OK)                                                                       \
        {                                                                                          \
            FlashFail(fl_s_, (uint32_t)__LINE__);                                                  \
        }                                                                                          \
    } while (0)

/* Bounded poll of the running operation, then FLASH_EndOperation. */
static void WaitOperation(uint32_t timeout_ms)
{
    uint32_t t0 = Ex_Millis();
    SPL_Status status = FLASH_PollOperation((uint8_t *)0);

    while (status == SPL_BUSY)
    {
        if (Ex_Expired(t0, timeout_ms) != 0U)
        {
            FlashFail(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
        status = FLASH_PollOperation((uint8_t *)0);
    }
    FL_CHECK(status); /* SPL_ERR_HW: error flags set by the operation */
    FL_CHECK(FLASH_EndOperation());
}

/* Error flags left by an earlier operation block a new one (PGSERR): show them, then clear. */
static void ClearOldFlags(void)
{
    uint32_t flags = 0U;

    EX_CHECK(FLASH_GetFlags(&flags));
    if ((flags & FLASH_SR_CLEARABLE) != 0U)
    {
        Ex_Print("old FLASH_SR flags ");
        Ex_PrintHex(flags);
        Ex_Print(" cleared\r\n");
        EX_CHECK(FLASH_ClearFlags(flags & FLASH_SR_CLEARABLE));
    }
}

static void Unlock(const LogTypeDef *log)
{
    ClearOldFlags();
    EX_CHECK(FLASH_Unlock());
    if (log->dual != 0U)
    {
        FL_CHECK(FLASH_ConfigAccelerator(0U, 1U, 0U)); /* ES0430 2.2.2: D-cache off */
    }
}

/* Lock, then flush the caches (after an erase, or on dual bank to restore the D-cache). */
static void Lock(const LogTypeDef *log, uint8_t erased)
{
    EX_WAIT(FLASH_Lock(), 2U);
    if ((erased != 0U) || (log->dual != 0U))
    {
        EX_CHECK(FLASH_ConfigAccelerator(0U, 0U, 0U)); /* caches must be off for the reset */
        EX_CHECK(FLASH_ResetCaches());
        EX_CHECK(FLASH_ConfigAccelerator(0U, 1U, 1U));
    }
}

static void LogLocate(LogTypeDef *log)
{
    FLASH_GeometryTypeDef geo;
    uint32_t image_end = ImageEnd();

    EX_CHECK(FLASH_GetGeometry(&geo));
    log->page = geo.pages_per_bank - 1U;
    log->slots = geo.page_size / 8U;
    log->dual = (geo.banks == 2U) ? 1U : 0U;
    if (log->dual != 0U)
    {
        uint8_t swapped = 0U;

        EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_SYSCFG)); /* SYSCFG reads need its clock */
        EX_CHECK(SYSCFG_GetFlashBankSwap(&swapped));
        if (swapped != 0U)
        {
            Ex_Print("refused: bank swap active (FB_MODE = 1), bank 2 holds the running code\r\n");
            Ex_Fatal(SPL_ERR_STATE, (uint32_t)__LINE__);
        }
        log->bank = FLASH_BANK_2;
        log->address = BANK2_BASE + (log->page * geo.page_size);
    }
    else
    {
        log->bank = FLASH_BANK_1;
        log->address = FLASH_BASE + (log->page * geo.page_size);
    }
    Ex_Print("flash ");
    Ex_PrintU32(geo.size_kb);
    Ex_Print(" KB, ");
    Ex_PrintU32(geo.banks);
    Ex_Print(" bank(s); log page ");
    Ex_PrintU32(log->page);
    Ex_Print(" of bank ");
    Ex_PrintU32(log->bank);
    Ex_Print(" at ");
    Ex_PrintHex(log->address);
    Ex_Print(", image ends at ");
    Ex_PrintHex(image_end);
    Ex_Print("\r\n");
    if (image_end > log->address)
    {
        /* Never erase blind: the page would hold code or initial data of this image. */
        Ex_Print("refused: the image overlaps the log page\r\n");
        Ex_Fatal(SPL_ERR_STATE, (uint32_t)__LINE__);
    }
}

static uint8_t SlotErased(const LogTypeDef *log, uint32_t slot)
{
    return ((SlotWord(log, slot, 0U) == ERASED_WORD) && (SlotWord(log, slot, 1U) == ERASED_WORD))
               ? 1U
               : 0U;
}

/* Records are written in slot order: the first erased slot ends the log. Returns 0 when a
 * programmed slot follows an erased one: the page does not hold a log of this format (for
 * example data of another program) and must be erased before use. */
static uint8_t LogScan(LogTypeDef *log)
{
    uint32_t slot = 0U;
    uint32_t i;

    while ((slot < log->slots) && (SlotErased(log, slot) == 0U))
    {
        slot++;
    }
    log->used = slot;
    log->next_seq = (slot == 0U) ? 1U : (SlotWord(log, slot - 1U, 1U) + 1U);
    if (log->next_seq == ERASED_WORD)
    {
        log->next_seq = 1U; /* never write an all-ones high word */
    }
    for (i = slot; i < log->slots; i++)
    {
        if (SlotErased(log, i) == 0U)
        {
            return 0U;
        }
    }
    return 1U;
}

static void LogErase(LogTypeDef *log)
{
    Unlock(log);
    FL_CHECK(FLASH_ErasePageStart(log->bank, log->page));
    WaitOperation(ERASE_TIMEOUT_MS);
    Lock(log, 1U); /* erase does not update the caches: flush */
    log->used = 0U;
}

/* Appends one record; erases the page first when it is full. */
static void LogAppend(LogTypeDef *log, uint32_t value, uint8_t quiet)
{
    uint32_t address;
    uint64_t data;

    if (log->used >= log->slots)
    {
        Ex_Print("page full: erase, restart at slot 0\r\n");
        LogErase(log);
    }
    address = log->address + (log->used * 8U);
    data = ((uint64_t)log->next_seq << 32U) | (uint64_t)value;

    Unlock(log);
    FL_CHECK(FLASH_ProgramDoubleWordStart(address, data));
    WaitOperation(PROGRAM_TIMEOUT_MS);
    Lock(log, 0U);
    if (*(const volatile uint64_t *)address != data)
    {
        Ex_Print("verify FAIL at ");
        Ex_PrintHex(address);
        Ex_Print("\r\n");
        Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__);
    }
    if (quiet == 0U)
    {
        Ex_Print("append slot ");
        Ex_PrintU32(log->used);
        Ex_Print(": seq ");
        Ex_PrintU32(log->next_seq);
        Ex_Print(", value ");
        Ex_PrintHex(value);
        Ex_Print(", verify PASS\r\n");
    }
    log->used++;
    log->next_seq++;
    if (log->next_seq == ERASED_WORD)
    {
        log->next_seq = 1U;
    }
}

static void LogPrintNewest(const LogTypeDef *log)
{
    Ex_Print("log: ");
    Ex_PrintU32(log->used);
    Ex_Print(" of ");
    Ex_PrintU32(log->slots);
    Ex_Print(" slots used");
    if (log->used != 0U)
    {
        Ex_Print(", newest seq ");
        Ex_PrintU32(SlotWord(log, log->used - 1U, 1U));
        Ex_Print(" value ");
        Ex_PrintHex(SlotWord(log, log->used - 1U, 0U));
    }
    Ex_Print("\r\n");
}

int main(void)
{
    LogTypeDef log;
    uint8_t last = 0U;
    uint8_t stable = 0U;
    uint32_t since = 0U;
    uint32_t pressed_at = 0U;

    Ex_Init();
    Ex_Print("\r\nFLASH_DataLog: record log in the last flash page\r\n");
    /* Known accelerator state (reset values: prefetch 0, I-cache 1, D-cache 1). */
    EX_CHECK(FLASH_ConfigAccelerator(0U, 1U, 1U));

    LogLocate(&log);
    if (LogScan(&log) == 0U)
    {
        Ex_Print("page holds no log of this format (programmed slot after an erased one): "
                 "erase\r\n");
        LogErase(&log);
        (void)LogScan(&log); /* erased page: always consistent */
    }
    LogPrintNewest(&log);
    LogAppend(&log, BOOT_TAG + log.used, 0U);
    Ex_Print("B1 short: append, B1 > 1 s: fill the page\r\n");

    for (;;)
    {
        uint8_t now = Ex_ButtonPressed();

        if (now != last)
        {
            last = now;
            since = Ex_Millis();
        }
        else if ((now != stable) && (Ex_Expired(since, DEBOUNCE_MS) != 0U))
        {
            stable = now;
            if (stable != 0U)
            {
                pressed_at = Ex_Millis();
            }
            else if (Ex_Expired(pressed_at, LONG_PRESS_MS) != 0U)
            {
                Ex_Print("filling the page\r\n");
                while (log.used < log.slots)
                {
                    LogAppend(&log, Ex_Millis(), 1U);
                }
                LogPrintNewest(&log);
            }
            else
            {
                LogAppend(&log, Ex_Millis(), 0U);
                LogPrintNewest(&log);
            }
        }
        else
        {
            /* nothing to do in this pass */
        }
        Ex_Led(stable);
    }
}
