/* SPDX-License-Identifier: MIT */
/* SYSCFG_CcmSram: the CCM SRAM of the STM32G4 and the SYSCFG functions around it.
 *  1. Layout: the CCM SRAM (10 KB on G431, 32 KB on G474, 16 KB on G491; 1 KB pages) is mapped
 *     at 0x10000000 and aliased right after SRAM2 (0x20005800 on G431, 0x20018000 on G474 and
 *     G491), giving one continuous RAM with SRAM1 + SRAM2 (RM0440 2.4). The example finds out
 *     which CCM pages this image itself uses (static data, and the stack with a 2 KB reserve)
 *     and touches only the free ones.
 *     With the GNU ld template script (RAM = 32 KB at 0x20000000, _estack at its top) the G431
 *     stack lies at the top of the CCM alias (pages 8 and 9): the global erase is skipped there,
 *     a free page is still used for the rest. The Keil project (Arm startup, 1 KB stack in the
 *     ZI data, no scatter file) keeps stack and data in SRAM1: all CCM pages are free and the
 *     erase runs on G431 too. On G474 / G491 the 32 KB RAM ends below the alias: all CCM free.
 *  2. Two views of one page: CPU writes through 0x1000xxxx (D-code bus), reads back through
 *     the 0x2000xxxx alias; then the DMA writes the page (the DMA reaches the CCM only through
 *     the alias, RM0440 2.4) and the CPU checks it through 0x1000xxxx.
 *  3. Hardware erase (only when no CCM page is in use): SYSCFG_CcmEraseStart, bounded poll of
 *     SYSCFG_CcmEraseStatus, every word checked to be 0.
 *  4. Write protection of the free page: filled first, then SYSCFG_CcmWriteProtect (write
 *     once, cleared only by a system reset). A DMA write into the protected page follows; RM0440
 *     does not state the bus response, so the TE flag and whether the page changed are printed
 *     as observed. The CPU never writes a protected page here (a CPU fault would stop the demo).
 *  5. Other SYSCFG settings: memory mode at address 0, FPU interrupt enables (reset value
 *     0x7C000000: all but INEXACT), I/O analog switch supply (VDDA = 3.3 V on the Nucleo, so
 *     SYSCFG_ANASW_VDDA, RM0440 Table 60), SRAM parity error flag.
 * Code and data placement idea (not done here, it needs a linker script change): give the CCM
 * its own region (CCMRAM at 0x10000000), put time-critical functions into a section there
 * (__attribute__((section(".ccmram"))) / Keil scatter), copy them from flash at start-up and
 * call them at 0x1000xxxx: the core fetches them through the I-code bus with 0 wait states while
 * the DMA uses SRAM1 / SRAM2 on the system bus; keep the CCM out of the RAM region that holds
 * the stack if the erase or the write protection is used.
 * Shows: SYSCFG clock first (every SYSCFG call returns SPL_ERR_STATE with it off), the alias
 * arithmetic, SYSCFG_CcmEraseStart / SYSCFG_CcmEraseStatus (BUSY = still erasing, bounded),
 * SYSCFG_CcmWriteProtect / SYSCFG_GetCcmWriteProtect, SYSCFG_GetMemoryMode,
 * SYSCFG_GetFpuInterrupts, SYSCFG_SetAnalogSwitchSupply, SYSCFG_GetParityError.
 * ERRATA ES0431 2.2.6: the first SRAM write after a system reset can be lost; the startup code
 * must dummy-read every SRAM (0x20000000, 0x20004000, 0x10000000 on G431) before using it. The
 * CMSIS startup used by the examples does not; the dummy read below only covers the CCM if
 * nothing touched it before main (on G431 the stack already did). */
#include "ex_board.h"

#define CCM_PAGE_BYTES 1024UL
#define CCM_PAGES (CCMSRAM_SIZE / CCM_PAGE_BYTES)
#define CCM_ALIAS (SRAM2_BASE + SRAM2_SIZE) /* CCM alias right after SRAM2 */
#define PAGE_WORDS (CCM_PAGE_BYTES / 4UL)
#define STACK_RESERVE 0x800UL /* GNU ld script _Min_Stack_Size: the stack may use 2 KB */
#define DMA_CH DMA1_Channel1
#define DMA_TC 0x2U /* channel flag nibble: GIF 1, TCIF 2, HTIF 4, TEIF 8 */
#define DMA_TE 0x8U
#define WAIT_MS 10U

/* End of the static data and the initial stack pointer (word 0 of the vector table). */
#if defined(__ARMCC_VERSION)
extern char Image$$ZI$$Limit[];    /* Arm linker without scatter file (Keil projects) */
extern const uint32_t __Vectors[]; /* startup_stm32g4xx.s (Arm) */
#define DATA_END ((uint32_t)Image$$ZI$$Limit)
#define INITIAL_SP (__Vectors[0])
#else
extern char _ebss[];                  /* GNU ld script: end of .bss */
extern const uint32_t g_pfnVectors[]; /* startup_stm32g4xx.s (GCC) */
#define DATA_END ((uint32_t)_ebss)
#define INITIAL_SP (g_pfnVectors[0])
#endif

static uint32_t g_pattern[PAGE_WORDS];

static uint32_t CcmCoreAddress(uint32_t page)
{
    return CCMSRAM_BASE + (page * CCM_PAGE_BYTES);
}

static uint32_t CcmAliasAddress(uint32_t page)
{
    return CCM_ALIAS + (page * CCM_PAGE_BYTES);
}

static uint8_t Overlaps(uint32_t start, uint32_t end, uint32_t lo, uint32_t hi)
{
    return ((start < hi) && (lo < end)) ? 1U : 0U;
}

/* Bit mask of the CCM pages this image does not use. Used RAM: the static data from SRAM1_BASE
 * to DATA_END and, when the stack sits above the data (GNU ld script: stack at the top of the
 * RAM region), STACK_RESERVE bytes below the initial stack pointer. With the Arm startup the
 * stack is part of the static data (ZI) and needs no extra range. */
static uint32_t FreePages(void)
{
    uint32_t stack_lo = INITIAL_SP;
    uint32_t mask = 0U;
    uint32_t page;

    if (INITIAL_SP > DATA_END)
    {
        stack_lo = INITIAL_SP - STACK_RESERVE;
    }
    for (page = 0U; page < CCM_PAGES; page++)
    {
        uint32_t start = CcmAliasAddress(page);
        uint32_t end = start + CCM_PAGE_BYTES;

        if ((Overlaps(start, end, SRAM1_BASE, DATA_END) == 0U) &&
            (Overlaps(start, end, stack_lo, INITIAL_SP) == 0U))
        {
            mask |= 1UL << page;
        }
    }
    return mask;
}

/* Memory-to-memory DMA of one page, polled with a bound; returns TC / TE. */
static uint8_t DmaPage(uint32_t source, uint32_t destination)
{
    DMA_InitTypeDef cfg;
    uint32_t start;
    uint8_t flags = 0U;

    EX_WAIT(DMA_DeInit(DMA_CH), WAIT_MS);
    cfg.peripheral_address = source; /* MEM2MEM: CPAR = source, CMAR = destination */
    cfg.memory_address = destination;
    cfg.direction = 2U;
    cfg.count = (uint16_t)PAGE_WORDS;
    cfg.peripheral_width = 2U;
    cfg.memory_width = 2U;
    cfg.peripheral_increment = 1U;
    cfg.memory_increment = 1U;
    cfg.circular = 0U;
    cfg.priority = 2U;
    EX_CHECK(DMA_Init(DMA_CH, &cfg));
    EX_CHECK(DMA_Enable(DMA_CH, 1U)); /* memory-to-memory starts now */
    start = Ex_Millis();
    EX_CHECK(DMA_Flags(DMA_CH, &flags));
    while ((flags & (DMA_TC | DMA_TE)) == 0U)
    {
        if (Ex_Expired(start, WAIT_MS) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
        EX_CHECK(DMA_Flags(DMA_CH, &flags));
    }
    EX_WAIT(DMA_DeInit(DMA_CH), WAIT_MS);        /* also clears the flags */
    return (uint8_t)(flags & (DMA_TC | DMA_TE)); /* HT and GIF are set too, unused */
}

static uint32_t CountDifferent(uint32_t address, uint32_t xor_value)
{
    const volatile uint32_t *p = (const volatile uint32_t *)address;
    uint32_t i;
    uint32_t bad = 0U;

    for (i = 0U; i < PAGE_WORDS; i++)
    {
        bad += (p[i] != (g_pattern[i] ^ xor_value)) ? 1U : 0U;
    }
    return bad;
}

static void FillPattern(uint32_t seed)
{
    uint32_t i;

    for (i = 0U; i < PAGE_WORDS; i++)
    {
        g_pattern[i] = (i * 0x01000193UL) ^ seed;
    }
}

static void TwoViews(uint32_t page)
{
    volatile uint32_t *core = (volatile uint32_t *)CcmCoreAddress(page);
    uint32_t i;
    uint32_t bad_alias;
    uint32_t bad_dma;
    uint8_t flags;

    FillPattern(0x11111111UL);
    for (i = 0U; i < PAGE_WORDS; i++)
    {
        core[i] = g_pattern[i]; /* CPU, 0x1000xxxx view */
    }
    bad_alias = CountDifferent(CcmAliasAddress(page), 0U); /* 0x2000xxxx view */

    FillPattern(0x22222222UL);
    flags = DmaPage((uint32_t)&g_pattern[0], CcmAliasAddress(page)); /* DMA: alias only */
    bad_dma = CountDifferent(CcmCoreAddress(page), 0U);

    Ex_Print("page ");
    Ex_PrintU32(page);
    Ex_Print(": CPU write at ");
    Ex_PrintHex(CcmCoreAddress(page));
    Ex_Print(", read at ");
    Ex_PrintHex(CcmAliasAddress(page));
    Ex_Print(": wrong words ");
    Ex_PrintU32(bad_alias);
    Ex_Print("\r\n        DMA write to the alias, read at 0x1000xxxx: flags ");
    Ex_PrintHex(flags);
    Ex_Print(", wrong words ");
    Ex_PrintU32(bad_dma);
    Ex_Print(((bad_alias == 0U) && (bad_dma == 0U) && (flags == DMA_TC)) ? "  OK\r\n"
                                                                         : "  FAILED\r\n");
}

static void Erase(uint32_t free_mask)
{
    const volatile uint32_t *ccm = (const volatile uint32_t *)CCMSRAM_BASE;
    uint32_t i;
    uint32_t nonzero = 0U;

    if (free_mask != SYSCFG_CCM_PAGES_ALL)
    {
        Ex_Print("erase skipped: CCM pages ");
        Ex_PrintHex(~free_mask & SYSCFG_CCM_PAGES_ALL);
        Ex_Print(" hold this image's data or stack\r\n");
        return;
    }
    EX_CHECK(SYSCFG_CcmEraseStart());
    EX_WAIT(SYSCFG_CcmEraseStatus(), WAIT_MS); /* BUSY while CCMBSY / CCMER */
    for (i = 0U; i < (CCMSRAM_SIZE / 4UL); i++)
    {
        nonzero += (ccm[i] != 0U) ? 1U : 0U;
    }
    Ex_Print("hardware erase of ");
    Ex_PrintU32(CCMSRAM_SIZE / 1024UL);
    Ex_Print(" KB: non-zero words ");
    Ex_PrintU32(nonzero);
    Ex_Print((nonzero == 0U) ? "  OK\r\n" : "  FAILED\r\n");
}

static void Protect(uint32_t page)
{
    volatile uint32_t *core = (volatile uint32_t *)CcmCoreAddress(page);
    uint32_t i;
    uint32_t pages = 0U;
    uint32_t changed;
    uint8_t flags;

    /* Fill first: after the protection the page cannot be written until the next reset. */
    FillPattern(0x33333333UL);
    for (i = 0U; i < PAGE_WORDS; i++)
    {
        core[i] = g_pattern[i];
    }
    EX_CHECK(SYSCFG_CcmWriteProtect(1UL << page));
    EX_CHECK(SYSCFG_GetCcmWriteProtect(&pages));

    /* DMA tries to overwrite the page with the inverted pattern (source = a copy). */
    for (i = 0U; i < PAGE_WORDS; i++)
    {
        g_pattern[i] = ~g_pattern[i];
    }
    flags = DmaPage((uint32_t)&g_pattern[0], CcmAliasAddress(page));
    /* g_pattern now holds the inverted fill: words differing from ~g_pattern were changed. */
    changed = CountDifferent(CcmCoreAddress(page), 0xFFFFFFFFUL);

    Ex_Print("write protection: SWPR ");
    Ex_PrintHex(pages);
    Ex_Print(", DMA write into page ");
    Ex_PrintU32(page);
    Ex_Print(": flags ");
    Ex_PrintHex(flags);
    Ex_Print(((flags & DMA_TE) != 0U) ? " (TE)" : " (no TE)");
    Ex_Print(", words changed ");
    Ex_PrintU32(changed);
    Ex_Print((changed == 0U) ? "  page protected\r\n" : "  UNEXPECTED: page written\r\n");
}

static void OtherSettings(void)
{
    uint32_t mode = 0U;
    uint32_t fpu = 0U;
    uint8_t parity = 0U;

    EX_CHECK(SYSCFG_GetMemoryMode(&mode));
    EX_CHECK(SYSCFG_GetFpuInterrupts(&fpu));
    EX_CHECK(SYSCFG_SetAnalogSwitchSupply(SYSCFG_ANASW_VDDA)); /* VDDA 3.3 V > 2.4 V */
    EX_CHECK(SYSCFG_GetParityError(&parity));
    Ex_Print("MEM_MODE ");
    Ex_PrintU32(mode);
    Ex_Print((mode == (uint32_t)SYSCFG_MEM_FLASH) ? " (flash at 0)" : " (not flash)");
    Ex_Print(", FPU_IE ");
    Ex_PrintHex(fpu);
    Ex_Print(", analog switch supply VDDA, parity error flag ");
    Ex_PrintU32(parity);
    Ex_Print("\r\n");
}

int main(void)
{
    uint32_t free_mask;
    uint32_t page = 0U;

    Ex_Init();
    Ex_Print("\r\nSYSCFG_CcmSram: CCM SRAM views, erase, write protection\r\n");
    (void)*(const volatile uint32_t *)CCMSRAM_BASE; /* ERRATA ES0431 2.2.6, see header */

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_SYSCFG));
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DMA1));

    free_mask = FreePages();
    Ex_Print("CCM ");
    Ex_PrintU32(CCMSRAM_SIZE / 1024UL);
    Ex_Print(" KB at ");
    Ex_PrintHex(CCMSRAM_BASE);
    Ex_Print(", alias ");
    Ex_PrintHex(CCM_ALIAS);
    Ex_Print("; data end ");
    Ex_PrintHex(DATA_END);
    Ex_Print(", initial SP ");
    Ex_PrintHex(INITIAL_SP);
    Ex_Print("; free pages ");
    Ex_PrintHex(free_mask);
    Ex_Print("\r\n");

    if (free_mask == 0U)
    {
        Ex_Print("no free CCM page: views, erase and protection skipped\r\n");
    }
    else
    {
        while ((free_mask & (1UL << page)) == 0U)
        {
            page++; /* lowest free page: farthest away from a stack at the top */
        }
        TwoViews(page);
        Erase(free_mask);
        Protect(page);
    }
    OtherSettings();
    Ex_Print("done\r\n");

    for (;;)
    {
        Ex_LedToggle();
        Ex_DelayMs(500U);
    }
}
