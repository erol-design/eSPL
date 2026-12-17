/* SPDX-License-Identifier: MIT */
/* DMA_Circular: console input received by DMA into a 32-byte circular buffer. DMA1 channel 1
 * copies every byte USART2 receives (ST-LINK virtual COM port, 115200 8N1) into the buffer and
 * starts over at its beginning; the half-transfer (HT) and transfer-complete (TC) interrupts mark
 * each filled half. The main loop finds new bytes from DMA_Remaining, echoes them and shows the
 * HT / TC events as [HT] / [TC] between the echoed characters (every 16 typed characters).
 * Hold the user button B1 while typing: the main loop then stops reading for 3 s; more than 32
 * characters in that time overwrite unread data, and that is reported, not hidden.
 * Console use (this example is about the console): the transmit side stays the polled console of
 * ex_board.c; only the receive side moves to DMA (USART_DmaConfig with UE = 1 is allowed for
 * DMAR).
 *   DMA1 channel 1  USART2_RDR -> buffer, circular, DMAMUX request 52 (USART2_RX)
 * Shows: circular mode (the channel never stops; CNDTR reloads at the end), the producer position
 * computed from DMA_Remaining, HT / TC interrupts and the handler clearing only TC / HT / TE
 * (GIF stays while the channel runs, ES0548 2.4.1), the DMAMUX request routing, reception errors
 * captured from the USART (DMA copies RDR, it does not see PE / FE / NE / ORE), and the overwrite
 * of unread data detected from the HT / TC event count. */
#include "ex_board.h"

#define BUF_SIZE 32U
#define HALF (BUF_SIZE / 2U)
#define REQ_USART2_RX 52U /* RM0444 Table 55 */
#define DMA_TC 0x2U       /* channel flag nibble: GIF 1, TCIF 2, HTIF 4, TEIF 8 */
#define DMA_HT 0x4U
#define DMA_TE 0x8U
#define DMA_IT_ALL 0x7U /* DMA_Interrupts mask: bit0 TC, bit1 HT, bit2 TE */
#define RX_CH DMA1_Channel1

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
    if ((flags & DMA_STALE_FLAGS) != 0U)
    {
        EX_CHECK(DMA_ClearFlags(RX_CH, (uint8_t)(flags & DMA_STALE_FLAGS)));
    }
}

static uint32_t ProducerIndex(void)
{
    uint16_t remaining = 0U;

    EX_CHECK(DMA_Remaining(RX_CH, &remaining));
    return (BUF_SIZE - (uint32_t)remaining) % BUF_SIZE; /* CNDTR counts down, reloads at 0 */
}

static void StartReception(void)
{
    DMA_InitTypeDef cfg;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DMA1)); /* also clocks DMAMUX */
    cfg.peripheral_address = (uint32_t)&EX_CONSOLE->RDR;
    cfg.memory_address = (uint32_t)&g_buf[0];
    cfg.direction = 0U; /* peripheral -> memory */
    cfg.count = (uint16_t)BUF_SIZE;
    cfg.peripheral_width = 0U;
    cfg.memory_width = 0U;
    cfg.peripheral_increment = 0U;
    cfg.memory_increment = 1U;
    cfg.circular = 1U;
    cfg.priority = 2U;
    EX_CHECK(DMA_Init(RX_CH, &cfg));
    EX_CHECK(DMAMUX_SetRequest(RX_CH, REQ_USART2_RX));
    EX_CHECK(DMA_ClearFlags(RX_CH, 0xFU)); /* channel off: GIF may be cleared too */
    EX_CHECK(DMA_Interrupts(RX_CH, DMA_IT_ALL));

    EX_CHECK(NVIC_SetIrqPriority(DMA1_Channel1_IRQn, 1U));
    EX_CHECK(NVIC_ClearPending(DMA1_Channel1_IRQn));
    EX_CHECK(NVIC_Enable(DMA1_Channel1_IRQn));

    EX_CHECK(DMA_Enable(RX_CH, 1U));
    EX_CHECK(USART_DmaConfig(EX_CONSOLE, USART_DMA_RX)); /* RXNE now raises a DMA request */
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
    uint32_t tail = 0U;     /* next unread index */
    uint32_t consumed = 0U; /* bytes read since the start */
    uint32_t seen_ht = 0U;
    uint32_t seen_tc = 0U;

    Ex_Init();
    Ex_Print("\r\nDMA_Circular: console RX by circular DMA (32 bytes, HT / TC every 16)\r\n");
    Ex_Print("type; hold B1 to stop reading for 3 s\r\n");
    StartReception();

    for (;;)
    {
        uint32_t head = ProducerIndex();
        uint32_t errors = 0U;
        uint32_t arrived = g_halves * HALF; /* one snapshot of the ISR counter */

        /* Overwrite check: arrived bytes have certainly been received. A whole buffer (or more)
         * ahead of the reader cannot be read any more: at exactly 32 unread bytes head == tail
         * looks empty, beyond that unread bytes were overwritten. Report every unread byte that
         * the resynchronization (tail = head) drops, then go on with the new bytes. */
        if (arrived >= (consumed + BUF_SIZE))
        {
            arrived += head % HALF; /* estimate of all received bytes */
            Ex_Print("\r\n[overwritten: about ");
            Ex_PrintU32(arrived - consumed);
            Ex_Print(" unread bytes dropped]\r\n");
            consumed = arrived;
            tail = head;
        }
        while (tail != head)
        {
            Echo(g_buf[tail]);
            tail = (tail + 1U) % BUF_SIZE;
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
