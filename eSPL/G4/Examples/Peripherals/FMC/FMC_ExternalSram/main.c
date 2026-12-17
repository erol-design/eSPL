/* SPDX-License-Identifier: MIT */
/* FMC_ExternalSram: an asynchronous 16-bit SRAM (IS61WV51216, CY62157, AS6C8016 or similar,
 * 512K x 16 = 1 MB) on FMC NOR/SRAM sub-bank 1 (NE1, window 0x6000 0000), mode 1 (ACCMOD A)
 * timing at HCLK = 170 MHz, then a read-back check:
 *   1. data bus: walking ones on one location (shorted or open D0..D15),
 *   2. address bus: one unique value at each power-of-two offset A0..A18 (shorted or open
 *      address lines alias two locations),
 *   3. 4 KB block: halfword pattern derived from the address,
 *   4. byte lanes: 8-bit writes to the low and the high byte (NBL0 / NBL1),
 *   5. 32-bit access: one word is split by the FMC into two halfword accesses (low half first).
 * Mismatches are counted and printed; the example never hangs on a bad memory.
 * Board: needs a G473/G474/G483/G484 in a package with the full FMC bus (LQFP100 / LQFP128, e.g.
 * a custom board or STM32G474E-EVAL style hardware). The NUCLEO-G474RE (LQFP64) lacks most FMC
 * pins and cannot run this example; it still builds for it.
 * Pins (all AF12, DS12288 AF table):
 *   D0 PD14, D1 PD15, D2 PD0, D3 PD1, D4..D12 PE7..PE15, D13 PD8, D14 PD9, D15 PD10;
 *   A0 PF10, A1 PF7, A2..A5 PF2..PF5, A6..A9 PF12..PF15, A10..A15 PG0..PG5, A16..A18 PD11..PD13;
 *   NOE PD4 (SRAM /OE), NWE PD5 (/WE), NE1 PD7 (/CE), NBL0 PE0 (/LB), NBL1 PE1 (/UB).
 * In 16-bit mode the FMC drives HADDR[19:1] on A[18:0]: SRAM word n is at byte offset 2 x n.
 * Timing (HCLK 170 MHz, tHCLK = 5.88 ns), chosen to suit 10 ns and 55 ns parts alike:
 *   ADDSET 2, DATAST 10: read cycle (ADDSET + DATAST) = 12 HCLK = 70.6 ns >= tRC / tAA 55 ns
 *   + about 15 ns for the MCU output / input delays and the board; NOE low DATAST = 58.8 ns
 *   >= tDOE; write: NWE low DATAST = 58.8 ns >= tWP 40 ns, then DATAHLD + 1 = 1 HCLK data hold
 *   (RM0440 Figure 55). BUSTURN 3 = 17.6 ns between NE high and the next NE low, so that the
 *   SRAM has released the data bus after a read (tHZOE / tOHZ up to 18..20 ns on 55 ns parts)
 *   before the next access. A 10 ns part runs with ADDSET 0 / DATAST 3 / BUSTURN 1.
 * Shows: the FMC bus clock and all pins before the first access; FMC_NORSRAM_Disable first,
 * because BCR1 resets with MBKEN = 1 and FMC_NORSRAM_Init refuses an enabled sub-bank (STATE);
 * write_timing NULL without extended mode; FMC_GetBankAddress instead of a hard-coded window;
 * the window is Normal memory in the default memory map (no MPU set-up needed for SRAM); a
 * floating data bus often reads back the last written value, so the tests read other addresses
 * between write and compare to catch a missing chip. */
#include "ex_board.h"

#if defined(FMC_Bank1_R)

#define SRAM_BYTES 0x100000UL /* 512K x 16 */
#define ADDR_LINES 19U        /* A0..A18 */
#define BLOCK_HALFWORDS 2048U /* 4 KB block test */

static uint32_t g_errors;

static void PortPins(GPIO_TypeDef *port, uint32_t pins)
{
    GPIO_InitTypeDef pin;

    EX_CHECK(RCC_GpioClockEnable(port));
    GPIO_StructInit(&pin);
    pin.pins = pins;
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_VERY_HIGH;
    pin.pull = (uint32_t)GPIO_NO_PULL;
    pin.alternate = 12U; /* AF12 = FMC */
    EX_CHECK(GPIO_Init(port, &pin));
}

static void FmcPins(void)
{
    /* PD0 D2, PD1 D3, PD4 NOE, PD5 NWE, PD7 NE1, PD8..10 D13..15, PD11..13 A16..18,
     * PD14 D0, PD15 D1 */
    PortPins(GPIOD, 0xFFB3UL);
    /* PE0 NBL0, PE1 NBL1, PE7..15 D4..D12 */
    PortPins(GPIOE, 0xFF83UL);
    /* PF2..5 A2..A5, PF7 A1, PF10 A0, PF12..15 A6..A9 */
    PortPins(GPIOF, 0xF4BCUL);
    /* PG0..5 A10..A15 */
    PortPins(GPIOG, 0x003FUL);
}

static void FmcSramInit(void)
{
    FMC_NORSRAM_InitTypeDef init = {0};
    FMC_NORSRAM_TimingTypeDef timing = {0};

    init.mem_type = FMC_MEMTYPE_SRAM;
    init.data_width = FMC_WIDTH_16;
    init.mux = 0U;          /* separate address and data buses */
    init.flash_access = 0U; /* NOR only */
    init.burst = 0U;        /* asynchronous */
    init.wait_polarity = 0U;
    init.wait_config = 0U;
    init.write_enable = 1U;
    init.wait_enable = 0U; /* no NWAIT pin */
    init.extended_mode = 0U;
    init.async_wait = 0U;
    init.cram_page = FMC_CRAM_PAGE_NONE;
    init.write_burst = 0U;
    init.continuous_clock = 0U;
    init.write_fifo_disable = 0U;
    init.nbl_setup = 0U;

    timing.addr_setup = 2U;
    timing.addr_hold = 1U; /* not used in mode A, 0 is reserved */
    timing.data_setup = 10U;
    timing.bus_turnaround = 3U; /* 17.6 ns >= tHZOE of a 55 ns part */
    timing.clk_div = 0U;        /* asynchronous: not used */
    timing.data_latency = 0U;   /* asynchronous: not used */
    timing.access_mode = FMC_ACCESS_MODE_A;
    timing.data_hold = 0U;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_FMC));
    EX_CHECK(FMC_NORSRAM_Disable(FMC_NORSRAM_BANK1)); /* BCR1 resets with MBKEN = 1 */
    EX_CHECK(FMC_NORSRAM_Init(FMC_NORSRAM_BANK1, &init, &timing, NULL));
    EX_CHECK(FMC_NORSRAM_Enable(FMC_NORSRAM_BANK1));
}

static void Check(const char *test, uint32_t offset, uint32_t expected, uint32_t got)
{
    if (expected != got)
    {
        if (g_errors < 8U) /* print the first few only */
        {
            Ex_Print(test);
            Ex_Print(": offset ");
            Ex_PrintHex(offset);
            Ex_Print(" wrote ");
            Ex_PrintHex(expected);
            Ex_Print(" read ");
            Ex_PrintHex(got);
            Ex_Print("\r\n");
        }
        g_errors++;
    }
}

static void DataBusTest(uintptr_t base)
{
    volatile uint16_t *cell = (volatile uint16_t *)base;
    volatile uint16_t *other = (volatile uint16_t *)(base + 2U);
    uint32_t bit;

    for (bit = 0U; bit < 16U; bit++)
    {
        uint16_t value = (uint16_t)(1UL << bit);

        *cell = value;
        *other = (uint16_t)(~value); /* drive the bus to the inverse before reading */
        Check("data bus", 0U, value, *cell);
    }
}

static void AddressBusTest(uintptr_t base)
{
    uint32_t k;

    *(volatile uint16_t *)base = 0xAA00U;
    for (k = 0U; k < ADDR_LINES; k++)
    {
        uint32_t offset = 2UL << k; /* byte offset with only address line A(k) set */
        *(volatile uint16_t *)(base + offset) = (uint16_t)(0xAA01U + k);
    }
    Check("address bus", 0U, 0xAA00U, *(volatile uint16_t *)base);
    for (k = 0U; k < ADDR_LINES; k++)
    {
        uint32_t offset = 2UL << k;
        Check("address bus", offset, 0xAA01U + k, *(volatile uint16_t *)(base + offset));
    }
}

static uint16_t Pattern(uint32_t i)
{
    return (uint16_t)((i * 0x9E37UL) ^ 0x5A5AUL);
}

static void BlockTest(uintptr_t base)
{
    volatile uint16_t *block = (volatile uint16_t *)(base + 0x1000U);
    uint32_t i;

    for (i = 0U; i < BLOCK_HALFWORDS; i++)
    {
        block[i] = Pattern(i);
    }
    for (i = 0U; i < BLOCK_HALFWORDS; i++)
    {
        Check("block", 0x1000U + (2U * i), Pattern(i), block[i]);
    }
}

static void ByteLaneTest(uintptr_t base)
{
    volatile uint16_t *half = (volatile uint16_t *)(base + 0x40U);
    volatile uint8_t *bytes = (volatile uint8_t *)(base + 0x40U);

    *half = 0x1234U;
    bytes[0] = 0xABU; /* NBL0 only: high byte must stay 0x12 */
    Check("byte lane NBL0", 0x40U, 0x12ABU, *half);
    bytes[1] = 0xCDU; /* NBL1 only: low byte must stay 0xAB */
    Check("byte lane NBL1", 0x40U, 0xCDABU, *half);
}

static void WordTest(uintptr_t base)
{
    volatile uint32_t *word = (volatile uint32_t *)(base + 0x80U);
    volatile uint16_t *half = (volatile uint16_t *)(base + 0x80U);

    *word = 0xDEADBEEFUL; /* two halfword accesses: 0xBEEF at +0, 0xDEAD at +2 */
    Check("32-bit low", 0x80U, 0xBEEFU, half[0]);
    Check("32-bit high", 0x82U, 0xDEADU, half[1]);
    Check("32-bit word", 0x80U, 0xDEADBEEFUL, *word);
}

int main(void)
{
    uint32_t address = 0U;
    uintptr_t base;

    Ex_Init();
    Ex_SystemClock170MHz(); /* the timing above is calculated for HCLK = 170 MHz */
    Ex_Print("\r\nFMC_ExternalSram: 16-bit async SRAM on FMC NE1, mode A, ADDSET 2 DATAST 10 at "
             "170 MHz\r\n");
    FmcPins();
    FmcSramInit();
    EX_CHECK(FMC_GetBankAddress(FMC_REGION_NORSRAM1, &address));
    Ex_Print("window ");
    Ex_PrintHex(address);
    Ex_Print(", size ");
    Ex_PrintHex(SRAM_BYTES);
    Ex_Print("\r\n");
    base = (uintptr_t)address;

    DataBusTest(base);
    AddressBusTest(base);
    BlockTest(base);
    ByteLaneTest(base);
    WordTest(base);

    Ex_Print("errors: ");
    Ex_PrintU32(g_errors);
    Ex_Print("\r\n");
    Ex_Print((g_errors == 0U) ? "external SRAM OK\r\n"
                              : "external SRAM FAILED (check wiring, timing, VCC)\r\n");

    for (;;)
    {
        Ex_LedToggle(); /* slow blink = OK, fast blink = failed */
        Ex_DelayMs((g_errors == 0U) ? 1000U : 100U);
    }
}

#else /* FMC_Bank1_R */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nFMC_ExternalSram: needs a SKU with FMC (STM32G474 in LQFP100/128)\r\n");
    for (;;)
    {
    }
}

#endif /* FMC_Bank1_R */
