/* SPDX-License-Identifier: MIT */
/* USART_InterruptRing: USART1 transmit and receive by interrupt through two 128-byte ring
 * buffers, with the 8-frame hardware FIFOs on. One jumper loops USART1 back to itself: PC4
 * (Arduino D1, USART1_TX) to PC5 (Arduino D0, USART1_RX).
 *   1. Self-test: 2000 bytes of a known pattern are pushed into the TX ring as fast as it has
 *      room; the interrupt feeds the TX FIFO, the looped-back bytes land in the RX ring, the
 *      main loop compares them. Without the jumper nothing comes back: FAILED after the bound.
 *   2. Interactive: every character typed on the console (LPUART1) is sent out of USART1, and
 *      what the RX ring returns is printed. B1 prints the counters (lost bytes are counted and
 *      reported, never hidden).
 * USART1: 115200 8N1, kernel clock PCLK2 = 16 MHz (reset selection), x16 oversampling,
 * BRR = 16 MHz / 115200 = 139 (0.08 % error). One frame = 10 bit = 86.8 us, so 2000 bytes take
 * 174 ms; the 8-deep RX FIFO tolerates up to 8 x 86.8 = 694 us of interrupt latency.
 * Interrupt sources (FIFO mode, FIFOEN = 1):
 *   USART_IT_RXNE -> RXFNEIE: RX FIFO not empty (also ORE)
 *   USART_IT_TXE  -> TXFNFIE: TX FIFO not full; enabled only while the TX ring holds data,
 *                    disabled by the handler when the ring is empty (else it fires forever).
 * Shows: USART_InitEx + USART_FifoConfig with UE = 0, then USART_Enable and a bounded
 * USART_Ready poll; stale error flags and the NVIC pending bit cleared before the interrupt is
 * enabled (KSM-12); a handler that serves a bounded number of frames per entry, captures
 * USART_ErrorFlags before USART_ClearErrorFlags, and switches its own TX interrupt off; the
 * driver's serialization duty: USART_ITConfig is a CR1 read-modify-write also done by the
 * handler, so the main loop masks the USART1 interrupt (NVIC_Disable) around its call. */
#include "ex_board.h"

#define BAUD 115200UL
#define RING_SIZE 128U     /* power of two; one slot stays free */
#define ISR_MAX_FRAMES 16U /* frames served per direction and entry: FIFO depth 8 plus margin */
#define TEST_BYTES 2000U
#define TEST_TIMEOUT_MS 500U /* 174 ms of line time plus margin */
#define USART_IRQ_PRIORITY 2U

typedef struct
{
    volatile uint8_t data[RING_SIZE];
    volatile uint32_t head; /* written by the producer only */
    volatile uint32_t tail; /* written by the consumer only */
} Ring;

static Ring g_tx;                       /* producer: main loop, consumer: handler */
static Ring g_rx;                       /* producer: handler, consumer: main loop */
static volatile uint32_t g_rx_overruns; /* ORE: the RX FIFO was full, a frame is lost */
static volatile uint32_t g_rx_errors;   /* PE / FE / NE */
static volatile uint32_t g_rx_dropped;  /* RX ring full: the main loop was too slow */
static volatile uint32_t g_rx_max_fill; /* highest RX ring level seen by the handler */
static uint8_t g_rx_discard;            /* handler only: next frame had PE / FE / NE */

void USART1_IRQHandler(void);

static uint32_t RingLevel(const Ring *r)
{
    return (r->head - r->tail) & (RING_SIZE - 1U);
}

static uint8_t RingPut(Ring *r, uint8_t byte)
{
    uint32_t head = r->head;
    uint32_t next = (head + 1U) & (RING_SIZE - 1U);

    if (next == r->tail)
    {
        return 0U; /* full */
    }
    r->data[head] = byte;
    r->head = next; /* index written after the data: the consumer never sees an empty slot */
    return 1U;
}

static uint8_t RingGet(Ring *r, uint8_t *byte)
{
    uint32_t tail = r->tail;

    if (tail == r->head)
    {
        return 0U; /* empty */
    }
    *byte = r->data[tail];
    r->tail = (tail + 1U) & (RING_SIZE - 1U);
    return 1U;
}

static void ServeRx(void)
{
    uint32_t n;

    for (n = 0U; n < ISR_MAX_FRAMES; n++)
    {
        uint8_t byte = 0U;
        SPL_Status status = USART_TryRead(USART1, &byte);

        if (status == SPL_OK)
        {
            uint32_t level;

            if (g_rx_discard != 0U)
            {
                /* The frame flagged with PE / FE / NE (counted in g_rx_errors): read out of the
                 * FIFO and dropped, never delivered as data. */
                g_rx_discard = 0U;
                continue;
            }
            if (RingPut(&g_rx, byte) == 0U)
            {
                g_rx_dropped++; /* the byte is lost, but counted */
            }
            level = RingLevel(&g_rx);
            if (level > g_rx_max_fill)
            {
                g_rx_max_fill = level;
            }
        }
        else if (status == SPL_ERR_HW)
        {
            uint32_t errors = 0U;

            /* Capture first, then clear exactly the captured flags: an error arriving between the
             * two calls stays set and raises the interrupt again. The frame with PE / FE / NE
             * stays in the FIFO and is returned (possibly corrupt) by the next TryRead: it is
             * discarded there. With ORE alone the frame in RDR is valid (the lost one is the
             * frame after it) and is kept. */
            EX_CHECK(USART_ErrorFlags(USART1, &errors));
            if ((errors & USART_ISR_ORE) != 0U)
            {
                g_rx_overruns++;
            }
            if ((errors & (USART_ISR_PE | USART_ISR_FE | USART_ISR_NE)) != 0U)
            {
                g_rx_errors++;
                g_rx_discard = 1U;
            }
            if (errors != 0U)
            {
                EX_CHECK(USART_ClearErrorFlags(USART1, errors));
            }
        }
        else if (status == SPL_WOULD_BLOCK)
        {
            break; /* RX FIFO empty */
        }
        else
        {
            Ex_Fatal(status, (uint32_t)__LINE__);
        }
    }
}

static void ServeTx(void)
{
    uint32_t n;

    for (n = 0U; n < ISR_MAX_FRAMES; n++)
    {
        uint32_t tail = g_tx.tail;
        SPL_Status status;

        if (tail == g_tx.head)
        {
            /* Ring empty: TXFNF stays set while the FIFO has room, so the interrupt must be
             * switched off here; the main loop switches it on again with new data. */
            EX_CHECK(USART_ITConfig(USART1, USART_IT_TXE, 0U));
            break;
        }
        status = USART_TryWrite(USART1, g_tx.data[tail]);
        if (status == SPL_OK)
        {
            g_tx.tail = (tail + 1U) & (RING_SIZE - 1U);
        }
        else if (status == SPL_WOULD_BLOCK)
        {
            break; /* TX FIFO full: the next TXFNF interrupt continues */
        }
        else
        {
            Ex_Fatal(status, (uint32_t)__LINE__);
        }
    }
}

void USART1_IRQHandler(void)
{
    ServeRx(); /* reception first: a late RX frame is lost, a late TX frame only waits */
    ServeTx();
}

/* Starts the transmitter interrupt after new data entered the TX ring. USART_ITConfig is a CR1
 * read-modify-write and the handler writes CR1 too (it clears TXFNFIE): mask the USART1
 * interrupt around the call (per-instance serialization is the caller's duty). */
static void KickTx(void)
{
    EX_CHECK(NVIC_Disable(USART1_IRQn));
    EX_CHECK(USART_ITConfig(USART1, USART_IT_TXE, 1U));
    EX_CHECK(NVIC_Enable(USART1_IRQn));
}

static void UsartPins(void)
{
    GPIO_InitTypeDef pin;

    EX_CHECK(RCC_GpioClockEnable(GPIOC));
    GPIO_StructInit(&pin);
    pin.pins = (1UL << 4U) | (1UL << 5U); /* PC4 TX, PC5 RX */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_LOW;
    pin.pull = (uint32_t)GPIO_PULL_UP; /* RX idles high without the jumper: no false starts */
    pin.alternate = 7U;                /* AF7 = USART1 on PC4 / PC5 */
    EX_CHECK(GPIO_Init(GPIOC, &pin));
}

static void UsartInit(void)
{
    USART_InitExTypeDef cfg;
    uint8_t tx_ready = 0U;
    uint8_t rx_ready = 0U;
    uint32_t errors = 0U;
    uint32_t t0;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_USART1));
    EX_CHECK(RCC_GetUsartKernelClock(USART1, EX_HSE_HZ, &cfg.kernel_hz)); /* PCLK2 16 MHz */
    cfg.baudrate = BAUD;
    cfg.word_length = USART_WORDLENGTH_8B;
    cfg.parity = USART_PARITY_NONE;
    cfg.stop_bits = USART_STOPBITS_1;
    cfg.oversampling = USART_OVERSAMPLING_16;
    cfg.prescaler = USART_PRESC_DIV1;
    cfg.direction = (uint8_t)(USART_DIR_TX | USART_DIR_RX);
    cfg.flow_control = USART_FLOW_NONE;
    cfg.options = 0U;
    EX_CHECK(USART_InitEx(USART1, &cfg)); /* leaves UE = 0 and clears FIFOEN */
    /* FIFO on (UE = 0 field). The thresholds only matter for the threshold interrupts
     * (RXFTIE / TXFTIE), which are not used: RXFNE / TXFNF serve every single frame. */
    EX_CHECK(USART_FifoConfig(USART1, 1U, USART_FIFO_THRESHOLD_1_8, USART_FIFO_THRESHOLD_1_8));
    EX_CHECK(USART_Enable(USART1));

    /* TEACK / REACK follow UE after a few kernel clocks; bounded poll. */
    t0 = Ex_Millis();
    EX_CHECK(USART_Ready(USART1, &tx_ready, &rx_ready));
    while ((tx_ready == 0U) || (rx_ready == 0U))
    {
        if (Ex_Expired(t0, 5U) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
        EX_CHECK(USART_Ready(USART1, &tx_ready, &rx_ready));
    }

    /* KSM-12: a stale error (e.g. a glitch while the pins switched to AF) would raise the
     * interrupt at once; clear it and the NVIC pending bit before enabling. */
    EX_CHECK(USART_ErrorFlags(USART1, &errors));
    if (errors != 0U)
    {
        EX_CHECK(USART_ClearErrorFlags(USART1, errors));
    }
    EX_CHECK(NVIC_SetGrouping(NVIC_PRIOGROUP_4)); /* 4 preemption bits, no subpriority */
    EX_CHECK(NVIC_SetIrqPriority(USART1_IRQn, USART_IRQ_PRIORITY, 0U));
    EX_CHECK(NVIC_ClearPending(USART1_IRQn));
    EX_CHECK(USART_ITConfig(USART1, USART_IT_RXNE, 1U)); /* RXFNEIE, also ORE */
    EX_CHECK(NVIC_Enable(USART1_IRQn));
}

static uint8_t Pattern(uint32_t i)
{
    return (uint8_t)((i * 37U) + (i >> 8U));
}

static void PrintCounters(void)
{
    Ex_Print("counters: overruns ");
    Ex_PrintU32(g_rx_overruns);
    Ex_Print(", rx errors ");
    Ex_PrintU32(g_rx_errors);
    Ex_Print(", dropped (ring full) ");
    Ex_PrintU32(g_rx_dropped);
    Ex_Print(", RX ring max fill ");
    Ex_PrintU32(g_rx_max_fill);
    Ex_Print(" of ");
    Ex_PrintU32(RING_SIZE - 1U);
    Ex_Print("\r\n");
}

/* Self-test: returns the number of mismatched or missing bytes (0 = OK). */
static uint32_t SelfTest(void)
{
    uint32_t sent = 0U;
    uint32_t received = 0U;
    uint32_t mismatches = 0U;
    uint32_t t0 = Ex_Millis();

    while ((received < TEST_BYTES) && (Ex_Expired(t0, TEST_TIMEOUT_MS) == 0U))
    {
        uint8_t byte = 0U;
        uint32_t pushed = 0U;

        while ((sent < TEST_BYTES) && (RingPut(&g_tx, Pattern(sent)) != 0U))
        {
            sent++;
            pushed++;
        }
        if (pushed != 0U)
        {
            KickTx();
        }
        while (RingGet(&g_rx, &byte) != 0U)
        {
            if (byte != Pattern(received))
            {
                mismatches++;
            }
            received++;
        }
    }
    Ex_Print("self-test: sent ");
    Ex_PrintU32(sent);
    Ex_Print(", received ");
    Ex_PrintU32(received);
    Ex_Print(", mismatches ");
    Ex_PrintU32(mismatches);
    Ex_Print(" in ");
    Ex_PrintU32(Ex_Millis() - t0);
    Ex_Print(" ms\r\n");
    return mismatches + (TEST_BYTES - received);
}

int main(void)
{
    uint32_t failures;
    uint32_t seen_loss = 0U;
    uint8_t button_was = 0U;

    Ex_Init();
    Ex_Print("\r\nUSART_InterruptRing: USART1 TX/RX rings by interrupt + FIFO, wire PC4 (D1) to"
             " PC5 (D0)\r\n");
    UsartPins();
    UsartInit();

    failures = SelfTest();
    PrintCounters();
    Ex_Print((failures == 0U) ? "ring loop-back OK\r\n"
                              : "ring loop-back FAILED (check the jumper)\r\n");
    Ex_Led((failures == 0U) ? 1U : 0U);
    Ex_Print("type: characters go out of USART1 and come back through the RX ring; B1 = "
             "counters\r\n> ");

    for (;;)
    {
        uint8_t byte = 0U;
        uint8_t button = Ex_ButtonPressed();
        uint32_t loss = g_rx_overruns + g_rx_errors + g_rx_dropped;

        if (Ex_GetChar(&byte) != 0U)
        {
            if (RingPut(&g_tx, byte) != 0U)
            {
                KickTx();
            }
            else
            {
                Ex_Print("\r\n[TX ring full, character not sent]\r\n");
            }
        }
        while (RingGet(&g_rx, &byte) != 0U)
        {
            char text[2];

            if (byte == (uint8_t)'\r')
            {
                Ex_Print("\r\n> ");
            }
            else
            {
                text[0] = (char)byte;
                text[1] = '\0';
                Ex_Print(text);
            }
        }
        if (loss != seen_loss)
        {
            seen_loss = loss;
            Ex_Print("\r\n[input lost] ");
            PrintCounters();
        }
        if ((button != 0U) && (button_was == 0U))
        {
            Ex_Print("\r\n");
            PrintCounters();
            Ex_DelayMs(20U); /* debounce */
        }
        button_was = button;
    }
}
