/* SPDX-License-Identifier: MIT */
/* DMA_Circular: console input received by DMA into a 32-byte circular buffer. DMA1 channel 1
 * copies every byte LPUART1 receives (ST-LINK virtual COM port, 115200 8N1) into the buffer and
 * starts over at its beginning; the half-transfer (HT) and transfer-complete (TC) interrupts mark
 * each filled half. The main loop finds new bytes from DMA_Remaining, echoes them and shows the
 * HT / TC events as [HT] / [TC] between the echoed characters (every 16 typed characters).
 * Hold the user button B1 while typing: the main loop then stops reading for 3 s; 32 or more
 * characters in that time overwrite unread data, and that is reported, not hidden.
 * Console use (this example is about the console): the transmit side stays the polled console of
 * ex_board.c (Ex_Print keeps working); only the receive side moves to DMA (USART_DmaConfig with
 * UE = 1 is allowed for DMAR). Ex_GetChar is not used any more: the DMA now empties RDR.
 *   DMA1 channel 1  LPUART1_RDR -> buffer, 8 bit, circular, DMAMUX request 34 (LPUART1_RX,
 *                   RM0440 Table 93)
 *   One byte every 86.8 us at 115200 bit/s: a half (16 bytes) fills in 1.4 ms at full speed.
 * Shows: DMAMUX1 clock and DMAMUX_SetRequest with the channel disabled, circular mode (the
 * channel never stops; CNDTR reloads at the end), the producer position computed from
 * DMA_Remaining (CCL-2 DMA-13: only bytes up to that position are read), HT / TC interrupts and
 * the handler clearing only TC / HT / TE (GIF stays while the channel runs, ERRATA ES0431 2.3.1),
 * a DSB before the handler returns (ERRATA ES0431 2.1.3), reception errors captured from the
 * LPUART (the DMA copies RDR, it does not see PE / FE / NE / ORE), and the overwrite of unread
 * data detected from the absolute byte count (HT / TC event count plus CNDTR, see
 * ReceivedTotal). The DMA handler never touches LPUART1 (DMA driver
 * caller duty on the IRQ priority). */
#include "ex_board.h"

#define BUF_SIZE 32U
#define HALF (BUF_SIZE / 2U)
#define REQ_LPUART1_RX 34U /* RM0440 Table 93 */
#define DMA_TC 0x2U        /* channel flag nibble: GIF 1, TCIF 2, HTIF 4, TEIF 8 */
#define DMA_HT 0x4U
#define DMA_TE 0x8U
#define DMA_EVENTS (DMA_TC | DMA_HT | DMA_TE)
#define DMA_IT_ALL 0x7U /* DMA_Interrupts mask: bit0 TC, bit1 HT, bit2 TE */
#define RX_CH DMA1_Channel1
#define RX_IRQ DMA1_Channel1_IRQn

static volatile uint8_t g_buf[BUF_SIZE];
static volatile uint32_t g_halves; /* HT + TC events: halves filled since the start */
static volatile uint32_t g_ht;
static volatile uint32_t g_tc;
static volatile uint32_t g_te;

void DMA1_Channel1_IRQHandler(void);

void DMA1_Channel1_IRQHandler(void)
{
    uint8_t flags = 0U;

    EX_CHECK(DMA_Flags(RX_CH, &flags));
    flags &= (uint8_t)DMA_EVENTS;
    if ((flags & DMA_HT) != 0U)
    {
        g_ht++;
        g_halves++;
    }
    if ((flags & DMA_TC) != 0U)
    {
        g_tc++;
        g_halves++;
    }
    if ((flags & DMA_TE) != 0U)
    {
        g_te++; /* bus error: the hardware disabled the channel */
    }
    if (flags != 0U)
    {
        EX_CHECK(DMA_ClearFlags(RX_CH, flags)); /* never GIF while EN = 1 */
    }
    __DSB(); /* ERRATA ES0431 2.1.3: flag clear completed before the exception return */
}

/* Total number of bytes the DMA has written since the start (modulo 2^32). g_halves is read
 * FIRST, then CNDTR: every half counted in g_halves is then already written, so the true total
 * T satisfies 16 * h <= T. The handler runs within a few cycles of each HT / TC, so fewer than
 * two halves are ever pending and T < 16 * h + 32; the position p = T % 32 then gives T exactly
 * as 16 * h + ((p - 16 * h) % 32). Unlike "g_halves * 16" alone this is not rounded down to a
 * half (a lag of 32..47 bytes would otherwise go unnoticed) and it stays correct in the cycles
 * between a HT / TC flag and the handler run (p already in the next half, h not yet counted). */
static uint32_t ReceivedTotal(void)
{
    uint16_t remaining = 0U;
    uint32_t base = g_halves * HALF;
    uint32_t position;

    EX_CHECK(DMA_Remaining(RX_CH, &remaining));
    /* CNDTR counts down from BUF_SIZE and reloads at 0; it is never read as 0 in circular
     * mode, the modulo keeps the index in range anyway. */
    position = (BUF_SIZE - (uint32_t)remaining) % BUF_SIZE;
    return base + ((position - base) % BUF_SIZE);
}

static void StartReception(void)
{
    DMA_InitTypeDef cfg;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DMA1));
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DMAMUX1)); /* separate clock on G4 */
    cfg.peripheral_address = (uint32_t)&EX_CONSOLE->RDR;
    cfg.memory_address = (uint32_t)&g_buf[0];
    cfg.direction = 0U; /* peripheral -> memory */
    cfg.count = (uint16_t)BUF_SIZE;
    cfg.peripheral_width = 0U; /* 8-bit reads of RDR: 8N1 data */
    cfg.memory_width = 0U;
    cfg.peripheral_increment = 0U;
    cfg.memory_increment = 1U;
    cfg.circular = 1U;
    cfg.priority = 2U;
    EX_CHECK(DMA_Init(RX_CH, &cfg));
    EX_CHECK(DMAMUX_SetRequest(RX_CH, REQ_LPUART1_RX)); /* channel still disabled */
    EX_CHECK(DMA_ClearFlags(RX_CH, 0xFU));              /* channel off: GIF may be cleared */
    EX_CHECK(DMA_Interrupts(RX_CH, DMA_IT_ALL));

    EX_CHECK(NVIC_SetGrouping(NVIC_PRIOGROUP_4)); /* reset grouping, set explicitly */
    EX_CHECK(NVIC_SetIrqPriority(RX_IRQ, 2U, 0U));
    EX_CHECK(NVIC_ClearPending(RX_IRQ));
    EX_CHECK(NVIC_Enable(RX_IRQ));

    EX_CHECK(DMA_Enable(RX_CH, 1U));
    /* Last: from now on RXNE raises a DMA request instead of waiting for a CPU read. */
    EX_CHECK(USART_DmaConfig(EX_CONSOLE, USART_DMA_RX));
}

static void Echo(uint8_t byte)
{
    if (byte == (uint8_t)'\r')
    {
        Ex_Print("\r\n");
    }
    else
    {
        EX_WAIT(USART_TryWrite(EX_CONSOLE, byte), 5U);
    }
}

int main(void)
{
    uint32_t consumed = 0U; /* bytes read (or dropped) since the start; index = consumed % 32 */
    uint32_t seen_ht = 0U;
    uint32_t seen_tc = 0U;

    Ex_Init();
    Ex_Print("\r\nDMA_Circular: console RX by circular DMA (32 bytes, HT / TC every 16)\r\n");
    Ex_Print("type; hold B1 to stop reading for 3 s\r\n");
    StartReception();

    for (;;)
    {
        uint32_t total = ReceivedTotal();
        uint32_t limit;
        uint32_t errors = 0U;

        /* Overwrite check on absolute counts: 32 or more unread bytes means the reader's next
         * slot is (or is about to be) rewritten. Report the unread bytes the resynchronization
         * drops, then go on with the new bytes. */
        if ((total - consumed) >= BUF_SIZE)
        {
            Ex_Print("\r\n[overwritten: ");
            Ex_PrintU32(total - consumed);
            Ex_Print(" unread bytes dropped]\r\n");
            consumed = total;
        }
        limit = total; /* echo at most what had arrived at this pass start */
        while (consumed != limit)
        {
            uint8_t byte = g_buf[consumed % BUF_SIZE];

            /* Checked AFTER the read: if the DMA had not yet reached this slot again, the byte
             * is valid; otherwise the next pass reports the overwrite. */
            if ((ReceivedTotal() - consumed) >= BUF_SIZE)
            {
                break;
            }
            Echo(byte);
            consumed++;
        }
        if (g_ht != seen_ht)
        {
            seen_ht = g_ht;
            Ex_Print("[HT]");
        }
        if (g_tc != seen_tc)
        {
            seen_tc = g_tc;
            Ex_Print("[TC]");
        }
        if (g_te != 0U)
        {
            Ex_Print("\r\nDMA transfer error\r\n");
            Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__);
        }

        /* Capture first, then clear exactly the captured flags (an error arriving between the
         * two calls stays set for the next pass). */
        EX_CHECK(USART_ErrorFlags(EX_CONSOLE, &errors));
        if (errors != 0U)
        {
            EX_CHECK(USART_ClearErrorFlags(EX_CONSOLE, errors));
            Ex_Print("\r\n[rx error flags ");
            Ex_PrintHex(errors); /* bit0 PE, bit1 FE, bit2 NE, bit3 ORE */
            Ex_Print("]\r\n");
        }

        if (Ex_ButtonPressed() != 0U)
        {
            Ex_Led(1U);
            Ex_DelayMs(3000U); /* the DMA keeps writing, nobody reads */
            Ex_Led(0U);
        }
    }
}
