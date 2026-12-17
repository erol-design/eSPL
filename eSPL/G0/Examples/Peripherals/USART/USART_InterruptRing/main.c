/* SPDX-License-Identifier: MIT */
/* USART_InterruptRing: console input by interrupt. The USART2 receive interrupt (ST-LINK virtual
 * COM port, 115200 8N1) moves every byte into a 64-byte ring buffer; the main loop takes complete
 * lines out of the ring and answers them. Two commands provoke the two ways input is lost, and
 * both are reported, never hidden:
 *   busy   main masks the console interrupt for 2 s (a long critical section): type during it and
 *          the receiver overruns (ORE) once its FIFO is full;
 *   stop   main stops reading the ring for 3 s: type more than 63 characters and the ring is full,
 *          the interrupt drops the extra bytes and counts them;
 *   stat   prints the counters. Any other line is echoed with its length.
 * Console re-init (this example is about the console): USART_InitEx with the same 115200 8N1,
 * plus the 8-byte RX FIFO where the instance has one (USART2 is FULL on G07x / G0Bx, BASIC
 * without FIFO on G03x / G05x).
 * Shows: USART_Disable before a re-init (BUSY until the last frame left), USART_InitEx /
 * USART_FifoConfig / USART_Enable / bounded USART_Ready poll, stale error flags cleared before the
 * interrupt is enabled, NVIC priority / pending / enable (caller duties), the shared vector name
 * (USART2_LPUART2 on G0B1 / G0C1, USART2 elsewhere), an ISR that captures USART_ErrorFlags before
 * clearing them, and the driver's serialization duty: the main loop calls USART_TryWrite on the
 * same instance as the ISR, so it masks the console interrupt (NVIC_Disable) while it prints. */
#include "ex_board.h"

#if defined(LPUART2)
#define CONSOLE_IRQN USART2_LPUART2_IRQn
#define CONSOLE_IRQ_HANDLER USART2_LPUART2_IRQHandler
#else
#define CONSOLE_IRQN USART2_IRQn
#define CONSOLE_IRQ_HANDLER USART2_IRQHandler
#endif

#define RING_SIZE 64U /* power of two; one slot stays free */
#define LINE_MAX 40U
#define ISR_MAX_BYTES 16U /* bytes served per interrupt entry: FIFO depth 8 plus margin */

static volatile uint8_t g_ring[RING_SIZE];
static volatile uint32_t g_head; /* written by the ISR only */
static volatile uint32_t g_tail; /* written by the main loop only */
static volatile uint32_t g_overruns;
static volatile uint32_t g_rx_errors; /* PE / FE / NE */
static volatile uint32_t g_dropped;   /* ring full */

void CONSOLE_IRQ_HANDLER(void);

void CONSOLE_IRQ_HANDLER(void)
{
    uint32_t n;

    for (n = 0U; n < ISR_MAX_BYTES; n++)
    {
        uint8_t byte = 0U;
        SPL_Status status = USART_TryRead(EX_CONSOLE, &byte);

        if (status == SPL_OK)
        {
            uint32_t next = (g_head + 1U) & (RING_SIZE - 1U);

            if (next == g_tail)
            {
                g_dropped++; /* main loop too slow: the byte is lost, but counted */
            }
            else
            {
                g_ring[g_head] = byte;
                g_head = next;
            }
        }
        else if (status == SPL_ERR_HW)
        {
            uint32_t errors = 0U;

            /* Capture first, then clear exactly the captured flags (an error arriving between
             * the two calls stays set and raises the interrupt again). */
            EX_CHECK(USART_ErrorFlags(EX_CONSOLE, &errors));
            if ((errors & USART_ISR_ORE) != 0U)
            {
                g_overruns++;
            }
            if ((errors & (USART_ISR_PE | USART_ISR_FE | USART_ISR_NE)) != 0U)
            {
                g_rx_errors++;
            }
            if (errors != 0U)
            {
                EX_CHECK(USART_ClearErrorFlags(EX_CONSOLE, errors));
            }
        }
        else if (status == SPL_WOULD_BLOCK)
        {
            break; /* receiver empty */
        }
        else
        {
            Ex_Fatal(status, (uint32_t)__LINE__);
        }
    }
}

/* The ISR uses the same USART instance: keep it out while the main loop prints. */
static void ConsoleLock(void)
{
    EX_CHECK(NVIC_Disable(CONSOLE_IRQN));
}

static void ConsoleUnlock(void)
{
    EX_CHECK(NVIC_Enable(CONSOLE_IRQN));
}

static uint8_t RingGet(uint8_t *byte)
{
    uint32_t tail = g_tail;

    if (tail == g_head)
    {
        return 0U;
    }
    *byte = g_ring[tail];
    g_tail = (tail + 1U) & (RING_SIZE - 1U);
    return 1U;
}

static void ConsoleReinit(void)
{
    USART_InitExTypeDef cfg;
    uint8_t tx_ready = 0U;
    uint8_t rx_ready = 0U;
    uint32_t errors = 0U;
    uint32_t t0;

    EX_WAIT(USART_Disable(EX_CONSOLE), 10U); /* UE = 0 needed by InitEx; BUSY while sending */
    EX_CHECK(RCC_GetUsartKernelClock(EX_CONSOLE, 0U, &cfg.kernel_hz));
    cfg.baudrate = EX_CONSOLE_BAUD;
    cfg.word_length = USART_WORDLENGTH_8B;
    cfg.parity = USART_PARITY_NONE;
    cfg.stop_bits = USART_STOPBITS_1;
    cfg.oversampling = USART_OVERSAMPLING_16;
    cfg.prescaler = USART_PRESC_DIV1;
    cfg.direction = (uint8_t)(USART_DIR_TX | USART_DIR_RX);
    cfg.flow_control = USART_FLOW_NONE;
    cfg.options = 0U;
    EX_CHECK(USART_InitEx(EX_CONSOLE, &cfg));
#if SPL_G0_USART2_FULL
    /* 8 frames of RX FIFO: survives short interrupt latencies. The thresholds only matter for
     * the threshold interrupts, which are not used here. */
    EX_CHECK(USART_FifoConfig(EX_CONSOLE, 1U, USART_FIFO_THRESHOLD_1_8, USART_FIFO_THRESHOLD_1_8));
#endif
    EX_CHECK(USART_Enable(EX_CONSOLE));

    /* TEACK / REACK follow UE after a few kernel clocks; bounded poll. */
    t0 = Ex_Millis();
    do
    {
        EX_CHECK(USART_Ready(EX_CONSOLE, &tx_ready, &rx_ready));
        if (Ex_Expired(t0, 5U) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
    } while ((tx_ready == 0U) || (rx_ready == 0U));

    /* Stale errors (e.g. noise while the ST-LINK enumerated) would raise the interrupt at once. */
    EX_CHECK(USART_ErrorFlags(EX_CONSOLE, &errors));
    if (errors != 0U)
    {
        EX_CHECK(USART_ClearErrorFlags(EX_CONSOLE, errors));
    }

    EX_CHECK(NVIC_SetIrqPriority(CONSOLE_IRQN, 2U));
    EX_CHECK(NVIC_ClearPending(CONSOLE_IRQN));
    EX_CHECK(USART_ITConfig(EX_CONSOLE, USART_IT_RXNE, 1U)); /* RXNE / RXFNE, also ORE */
    EX_CHECK(NVIC_Enable(CONSOLE_IRQN));
}

static uint8_t SameText(const uint8_t *line, uint32_t len, const char *word)
{
    uint32_t i;

    for (i = 0U; i < len; i++)
    {
        if ((word[i] == '\0') || (line[i] != (uint8_t)word[i]))
        {
            return 0U;
        }
    }
    return (word[len] == '\0') ? 1U : 0U;
}

static void PrintCounters(void)
{
    ConsoleLock();
    Ex_Print("overruns ");
    Ex_PrintU32(g_overruns);
    Ex_Print(", rx errors ");
    Ex_PrintU32(g_rx_errors);
    Ex_Print(", dropped (ring full) ");
    Ex_PrintU32(g_dropped);
    Ex_Print("\r\n> ");
    ConsoleUnlock();
}

static void HandleLine(const uint8_t *line, uint32_t len, uint32_t number)
{
    uint32_t i;

    if (SameText(line, len, "busy") != 0U)
    {
        ConsoleLock();
        Ex_Print("console interrupt masked for 2 s, type now\r\n");
        Ex_DelayMs(2000U); /* still locked: the receiver overruns when its FIFO is full */
        ConsoleUnlock();
        return;
    }
    if (SameText(line, len, "stop") != 0U)
    {
        ConsoleLock();
        Ex_Print("ring not read for 3 s, type more than 63 characters now\r\n");
        ConsoleUnlock();
        Ex_DelayMs(3000U); /* interrupt active, nobody empties the ring */
        return;
    }
    if (SameText(line, len, "stat") != 0U)
    {
        PrintCounters();
        return;
    }
    ConsoleLock();
    Ex_Print("line ");
    Ex_PrintU32(number);
    Ex_Print(" (");
    Ex_PrintU32(len);
    Ex_Print(" chars): ");
    for (i = 0U; i < len; i++)
    {
        EX_WAIT(USART_TryWrite(EX_CONSOLE, line[i]), 5U);
    }
    Ex_Print("\r\n> ");
    ConsoleUnlock();
}

int main(void)
{
    uint8_t line[LINE_MAX];
    uint32_t len = 0U;
    uint32_t lines = 0U;
    uint32_t seen_loss = 0U;

    Ex_Init();
    Ex_Print("\r\nUSART_InterruptRing: RX interrupt -> 64-byte ring -> lines\r\n");
    Ex_Print("commands: busy, stop, stat\r\n");
    ConsoleReinit();
    ConsoleLock();
    Ex_Print("> ");
    ConsoleUnlock();

    for (;;)
    {
        uint8_t byte = 0U;
        uint32_t loss = g_overruns + g_rx_errors + g_dropped;

        if (loss != seen_loss)
        {
            seen_loss = loss;
            ConsoleLock();
            Ex_Print("\r\n[input lost] ");
            ConsoleUnlock();
            PrintCounters();
        }
        if (RingGet(&byte) == 0U)
        {
            continue;
        }
        if ((byte == (uint8_t)'\r') || (byte == (uint8_t)'\n'))
        {
            if (len != 0U)
            {
                ConsoleLock();
                Ex_Print("\r\n");
                ConsoleUnlock();
                lines++;
                HandleLine(line, len, lines);
                len = 0U;
            }
        }
        else if (len < LINE_MAX)
        {
            line[len] = byte;
            len++;
            ConsoleLock();
            EX_WAIT(USART_TryWrite(EX_CONSOLE, byte), 5U); /* echo */
            ConsoleUnlock();
        }
        else
        {
            /* line too long: the rest of it is ignored until Enter */
        }
    }
}
