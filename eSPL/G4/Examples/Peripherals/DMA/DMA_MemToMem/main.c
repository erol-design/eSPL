/* SPDX-License-Identifier: MIT */
/* DMA_MemToMem: three memory-to-memory transfers on DMA1 channel 1, each ended by an interrupt.
 *   A  1 KiB SRAM -> SRAM, 32-bit words (256 items): transfer complete (TC) interrupt, data
 *      compared word by word, time from DMA_Enable to the TC handler in CPU cycles (DWT).
 *   B  16 bytes of a const table in flash -> 16 words in SRAM, source width 8 bit, destination
 *      width 32 bit: the DMA zero-extends every byte (RM0440 12.4.6, Table 89: B0 -> 000000B0).
 *   C  source address 0xB0000000 (reserved, RM0440 Figure 2): the DMA gets a bus error, sets
 *      TEIF, clears CCR.EN by hardware and raises the transfer error (TE) interrupt; CNDTR shows
 *      how many items were left. A missing TE is reported as an unexpected result.
 * Clock: HSI16 16 MHz after reset (no PLL). At 16 MHz the flash runs with 0 wait states.
 *   Case A moves 256 words: one read and one write per item on the AHB, so expect a few cycles
 *   per word (the printed number includes the interrupt entry).
 * Memory-to-memory transfers start as soon as the channel is enabled (software trigger): no
 * DMAMUX request is needed, so only the DMA1 clock is enabled.
 * Shows: DMA_Init with direction 2 (MEM2MEM: CPAR = source, CMAR = destination), DMA_Interrupts
 * after DMA_Init (DMA_Init writes the whole CCR, including the interrupt enables) and with the
 * channel disabled, stale flags cleared before the interrupt enable and the NVIC pending bit
 * cleared before NVIC_Enable (KSM-12), the handler clearing only TC / HT / TE with DMA_ClearFlags
 * (GIF is refused while EN = 1, ERRATA ES0431 2.3.1; after TC in normal mode EN stays 1), the
 * buffers left alone by the CPU until TC, the channel released with DMA_DeInit (bounded BUSY
 * retry) before it is set up again, and a DSB before the handler returns (ERRATA ES0431 2.1.3:
 * otherwise the still-buffered flag clear can make the same interrupt run twice).
 * DWT cycle counter: Cortex-M4 core register, no driver API (CMSIS DWT / CoreDebug used). */
#include "ex_board.h"

#define DMA_CH DMA1_Channel1
#define DMA_IRQ DMA1_Channel1_IRQn
#define WORDS 256U
#define PACK_BYTES 16U
#define RESERVED_ADDRESS 0xB0000000UL /* RM0440 Figure 2: 0xA0001800..0xBFFFFFFF reserved */
#define DMA_TC 0x2U                   /* channel flag nibble: GIF 1, TCIF 2, HTIF 4, TEIF 8 */
#define DMA_HT 0x4U
#define DMA_TE 0x8U
#define DMA_EVENTS (DMA_TC | DMA_HT | DMA_TE)
#define DMA_IT_TC_TE 0x5U /* DMA_Interrupts mask: bit0 TC, bit1 HT, bit2 TE */
#define WAIT_MS 10U

static uint32_t g_src[WORDS];
static uint32_t g_dst[WORDS];
static uint32_t g_unpacked[PACK_BYTES];
static const uint8_t g_table[PACK_BYTES] = {0x00U, 0x11U, 0x22U, 0x33U, 0x44U, 0x55U, 0x66U, 0x77U,
                                            0x88U, 0x99U, 0xAAU, 0xBBU, 0xCCU, 0xDDU, 0xEEU, 0xFFU};

static volatile uint8_t g_flags;   /* event flags seen by the handler (TC / TE) */
static volatile uint32_t g_events; /* handler runs */
static volatile uint32_t g_t_isr;  /* DWT cycle count at the first handler entry */

void DMA1_Channel1_IRQHandler(void);

void DMA1_Channel1_IRQHandler(void)
{
    uint8_t flags = 0U;
    uint32_t now = DWT->CYCCNT;

    EX_CHECK(DMA_Flags(DMA_CH, &flags));
    flags &= (uint8_t)DMA_EVENTS;
    if (flags != 0U)
    {
        /* Clear exactly the events seen; GIF stays (refused while EN = 1). */
        EX_CHECK(DMA_ClearFlags(DMA_CH, flags));
        if (g_events == 0U)
        {
            g_t_isr = now;
        }
        g_flags = (uint8_t)(g_flags | (flags & (DMA_TC | DMA_TE))); /* HT is set too, unused */
        g_events++;
    }
    __DSB(); /* ERRATA ES0431 2.1.3: flag clear completed before the exception return */
}

static void CycleCounterOn(void)
{
    /* No driver API: DWT is a core debug unit. TRCENA powers DWT, then CYCCNT counts HCLK. */
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    if ((DWT->CTRL & DWT_CTRL_NOCYCCNT_Msk) != 0U)
    {
        Ex_Print("DWT has no cycle counter on this core\r\n");
        Ex_Fatal(SPL_ERR_UNSUPPORTED, (uint32_t)__LINE__);
    }
    DWT->CYCCNT = 0U;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

/* Releases the channel (BUSY: EN read back 1, retried within WAIT_MS), configures it, enables TC
 * and TE interrupts and starts it. Memory-to-memory starts at DMA_Enable. Returns the DWT count
 * just before the start. */
static uint32_t StartTransfer(uint32_t source, uint32_t destination, uint16_t count,
                              uint8_t source_width, uint8_t destination_width)
{
    DMA_InitTypeDef cfg;
    uint32_t t0;

    EX_WAIT(DMA_DeInit(DMA_CH), WAIT_MS);
    cfg.peripheral_address = source;  /* MEM2MEM: the "peripheral" side is the source */
    cfg.memory_address = destination; /* and the "memory" side the destination */
    cfg.direction = 2U;
    cfg.count = count;
    cfg.peripheral_width = source_width;
    cfg.memory_width = destination_width;
    cfg.peripheral_increment = 1U;
    cfg.memory_increment = 1U;
    cfg.circular = 0U; /* circular is not allowed in memory-to-memory mode (RM0440 12.4.5) */
    cfg.priority = 2U;
    EX_CHECK(DMA_Init(DMA_CH, &cfg));
    EX_CHECK(DMA_ClearFlags(DMA_CH, 0xFU)); /* channel off: GIF may be cleared too */
    EX_CHECK(DMA_Interrupts(DMA_CH, DMA_IT_TC_TE));

    g_flags = 0U;
    g_events = 0U;
    g_t_isr = 0U;
    t0 = DWT->CYCCNT;
    EX_CHECK(DMA_Enable(DMA_CH, 1U)); /* transfer starts now */
    return t0;
}

/* Waits (bounded) until the handler has seen TC or TE. */
static void WaitEvent(void)
{
    uint32_t start = Ex_Millis();

    while (g_flags == 0U)
    {
        if (Ex_Expired(start, WAIT_MS) != 0U)
        {
            Ex_Print("no DMA interrupt within 10 ms\r\n");
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
    }
}

static void CaseWords(void)
{
    uint32_t i;
    uint32_t bad = 0U;
    uint32_t t0;

    for (i = 0U; i < WORDS; i++)
    {
        g_src[i] = (i * 0x9E3779B9UL) ^ 0x5A5A5A5AUL;
        g_dst[i] = 0U;
    }
    t0 = StartTransfer((uint32_t)&g_src[0], (uint32_t)&g_dst[0], (uint16_t)WORDS, 2U, 2U);
    WaitEvent();
    /* The CPU reads the destination only after TC (buffer ownership). */
    for (i = 0U; i < WORDS; i++)
    {
        bad += (g_dst[i] != g_src[i]) ? 1U : 0U;
    }
    Ex_Print("A  1 KiB SRAM->SRAM: flags ");
    Ex_PrintHex(g_flags);
    Ex_Print(", wrong words ");
    Ex_PrintU32(bad);
    Ex_Print(", ");
    Ex_PrintU32(g_t_isr - t0);
    Ex_Print(" cycles to the TC handler");
    Ex_Print(((g_flags == DMA_TC) && (bad == 0U)) ? "  OK\r\n" : "  FAILED\r\n");
}

static void CaseUnpack(void)
{
    uint32_t i;
    uint32_t bad = 0U;

    for (i = 0U; i < PACK_BYTES; i++)
    {
        g_unpacked[i] = 0xFFFFFFFFUL; /* the DMA must clear the upper 24 bits */
    }
    (void)StartTransfer((uint32_t)&g_table[0], (uint32_t)&g_unpacked[0], (uint16_t)PACK_BYTES, 0U,
                        2U);
    WaitEvent();
    for (i = 0U; i < PACK_BYTES; i++)
    {
        bad += (g_unpacked[i] != (uint32_t)g_table[i]) ? 1U : 0U;
    }
    Ex_Print("B  flash bytes -> SRAM words: [1] ");
    Ex_PrintHex(g_unpacked[1]);
    Ex_Print(" [15] ");
    Ex_PrintHex(g_unpacked[PACK_BYTES - 1U]);
    Ex_Print(", wrong words ");
    Ex_PrintU32(bad);
    Ex_Print(((g_flags == DMA_TC) && (bad == 0U)) ? "  OK\r\n" : "  FAILED\r\n");
}

static void CaseError(void)
{
    uint16_t remaining = 0U;

    (void)StartTransfer(RESERVED_ADDRESS, (uint32_t)&g_dst[0], 4U, 2U, 2U);
    WaitEvent();
    EX_CHECK(DMA_Remaining(DMA_CH, &remaining));
    Ex_Print("C  read from ");
    Ex_PrintHex(RESERVED_ADDRESS);
    Ex_Print(": flags ");
    Ex_PrintHex(g_flags);
    Ex_Print(", items left ");
    Ex_PrintU32(remaining);
    Ex_Print(((g_flags & DMA_TE) != 0U) ? "  TE as expected\r\n" : "  UNEXPECTED: no TE\r\n");
    /* The hardware cleared EN; DMA_DeInit resets the channel and its flags. */
    EX_WAIT(DMA_DeInit(DMA_CH), WAIT_MS);
}

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nDMA_MemToMem: DMA1 channel 1, memory-to-memory, TC / TE interrupts\r\n");
    CycleCounterOn();

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DMA1)); /* DMA driver caller duty */
    /* Reset grouping (4 preemption bits) set explicitly; the DMA handler gets preemption 2. */
    EX_CHECK(NVIC_SetGrouping(NVIC_PRIOGROUP_4));
    EX_CHECK(NVIC_SetIrqPriority(DMA_IRQ, 2U, 0U));
    EX_CHECK(NVIC_ClearPending(DMA_IRQ));
    EX_CHECK(NVIC_Enable(DMA_IRQ));

    CaseWords();
    CaseUnpack();
    CaseError();
    Ex_Print("done\r\n");

    for (;;)
    {
        Ex_LedToggle();
        Ex_DelayMs(500U);
    }
}
