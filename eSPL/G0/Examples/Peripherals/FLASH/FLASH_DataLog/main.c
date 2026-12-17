/* SPDX-License-Identifier: MIT */
/* FLASH_DataLog: a small record log in one reserved 2 KB flash page. Each record is one 64-bit
 * double word (high word = sequence number, low word = value), so a page holds 256 records and
 * every append is a single program operation without erasing. At start-up the page is scanned:
 * the newest record is the last programmed slot before the first erased one. One record is
 * appended per start (value = 0xB0070000 + number of records seen); a short press of B1 appends
 * one record (value = Ex_Millis), a press longer than 1 s fills the rest of the page so the next
 * append shows the wrap: the page is erased and the log restarts at slot 0 with the sequence
 * number continuing.
 *
 * Page choice: the second-to-last page of the last bank (page pages_per_bank - 2; on the
 * dual-bank STM32G0B1RE page 126 of bank 2 at 0x0807F000). Basic/ex_flash.c uses the last page,
 * so the two examples do not destroy each other's data; the image (a few KB from 0x08000000) is
 * far below. On a dual-bank device without bank swap the log sits in bank 2 while the code runs
 * from bank 1: an erase does not stall the CPU (with nSWAP_BANK = 0 the code runs from physical
 * bank 2 and the erase stalls it for up to 40 ms). A product reserves such pages in its linker
 * script.
 *
 * Shows: geometry query instead of a fixed address; error flags read before they are cleared;
 * unlock -> start -> bounded FLASH_PollOperation -> FLASH_EndOperation -> lock (no driver
 * waits); read-back verify of every record (device-layer duty); a sequence number that is never
 * 0xFFFFFFFF, so no record is all ones (ES0548 2.2.3: the driver refuses all-ones data).
 * Limits of this simple scheme: a power loss during the erase loses the whole history (a product
 * log uses two pages and erases the older one), a power loss during a program can leave a
 * double word with an ECC double error, whose read in the start-up scan raises the NMI (the
 * startup NMI_Handler loops; a product handles it with FLASH_GetEcc / FLASH_ClearEcc), and each
 * wrap costs one of the 10 000 erase cycles of the page. */
#include "ex_board.h"

#define LOG_SLOTS (FLASH_PAGE_BYTES / 8U) /* 256 double words */
#define ERASED_WORD 0xFFFFFFFFUL
#define ERASE_TIMEOUT_MS 100U /* tERASE 22..40 ms (datasheet) */
#define PROGRAM_TIMEOUT_MS 5U
#define DEBOUNCE_MS 30U
#define LONG_PRESS_MS 1000U
#define BOOT_TAG 0xB0070000UL

typedef struct
{
    uint32_t bank;
    uint32_t page;
    uint32_t address;
    uint32_t used;     /* programmed slots 0 .. used - 1 */
    uint32_t next_seq; /* sequence number of the next record */
} LogTypeDef;

static uint32_t SlotWord(const LogTypeDef *log, uint32_t slot, uint32_t high)
{
    return *(const volatile uint32_t *)(log->address + (slot * 8U) + ((high != 0U) ? 4U : 0U));
}

static void WaitOperation(uint32_t timeout_ms)
{
    uint32_t t0 = Ex_Millis();
    SPL_Status status = FLASH_PollOperation((uint8_t *)0);

    while (status == SPL_BUSY)
    {
        if (Ex_Expired(t0, timeout_ms) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
        status = FLASH_PollOperation((uint8_t *)0);
    }
    if (status == SPL_ERR_HW)
    {
        uint32_t flags = 0U;

        EX_CHECK(FLASH_GetFlags(&flags));
        Ex_Print("flash error flags ");
        Ex_PrintHex(flags);
        Ex_Print("\r\n");
    }
    EX_CHECK(status);
    EX_CHECK(FLASH_EndOperation());
}

static void LogLocate(LogTypeDef *log)
{
    FLASH_GeometryTypeDef geo;

    EX_CHECK(FLASH_GetGeometry(&geo));
    log->page = geo.pages_per_bank - 2U;
    if (geo.banks == 2U)
    {
        log->bank = FLASH_BANK_2;
        /* Physical bank 2 is the upper half unless the banks are swapped (nSWAP_BANK = 0). */
        log->address =
            ((geo.swapped != 0U) ? FLASH_BASE : geo.bank2_base) + (log->page * FLASH_PAGE_BYTES);
    }
    else
    {
        log->bank = FLASH_BANK_1;
        log->address = FLASH_BASE + (log->page * FLASH_PAGE_BYTES);
    }
}

/* Records are written in slot order: the first erased slot ends the log. */
static void LogScan(LogTypeDef *log)
{
    uint32_t slot = 0U;

    while ((slot < LOG_SLOTS) &&
           ((SlotWord(log, slot, 0U) != ERASED_WORD) || (SlotWord(log, slot, 1U) != ERASED_WORD)))
    {
        slot++;
    }
    log->used = slot;
    log->next_seq = (slot == 0U) ? 1U : (SlotWord(log, slot - 1U, 1U) + 1U);
    if (log->next_seq == ERASED_WORD)
    {
        log->next_seq = 1U; /* never write an all-ones high word */
    }
}

static void LogErase(LogTypeDef *log)
{
    uint32_t flags = 0U;

    /* Flags left by an earlier operation block a new one: show them, then clear. */
    EX_CHECK(FLASH_GetFlags(&flags));
    if ((flags & FLASH_SR_ERRORS) != 0U)
    {
        Ex_Print("old error flags ");
        Ex_PrintHex(flags);
        Ex_Print(" cleared\r\n");
        EX_CHECK(FLASH_ClearFlags(flags & FLASH_SR_CLEARABLE));
    }
    EX_WAIT(FLASH_Unlock(), 5U);
    EX_CHECK(FLASH_ErasePageStart(log->bank, log->page));
    WaitOperation(ERASE_TIMEOUT_MS);
    EX_CHECK(FLASH_Lock());
    log->used = 0U;
}

/* Appends one record; erases the page first when it is full. */
static void LogAppend(LogTypeDef *log, uint32_t value, uint8_t quiet)
{
    uint32_t address;
    uint64_t data;

    if (log->used >= LOG_SLOTS)
    {
        Ex_Print("page full: erase, restart at slot 0\r\n");
        LogErase(log);
    }
    address = log->address + (log->used * 8U);
    data = ((uint64_t)log->next_seq << 32U) | (uint64_t)value;

    EX_WAIT(FLASH_Unlock(), 5U);
    EX_CHECK(FLASH_ProgramDoubleWordStart(address, data));
    WaitOperation(PROGRAM_TIMEOUT_MS);
    EX_CHECK(FLASH_Lock());
    if (*(const volatile uint64_t *)address != data)
    {
        Ex_Print("verify FAILED at ");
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
        Ex_Print("\r\n");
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
    Ex_PrintU32(LOG_SLOTS);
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
    Ex_Print("\r\nFLASH_DataLog: record log in one flash page\r\n");

    LogLocate(&log);
    Ex_Print("log page ");
    Ex_PrintU32(log.page);
    Ex_Print(" of bank ");
    Ex_PrintU32(log.bank);
    Ex_Print(" at ");
    Ex_PrintHex(log.address);
    Ex_Print("\r\n");

    LogScan(&log);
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
                while (log.used < LOG_SLOTS)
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
        Ex_Led(stable);
    }
}
