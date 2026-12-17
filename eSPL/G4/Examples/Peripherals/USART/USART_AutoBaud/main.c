/* SPDX-License-Identifier: MIT */
/* USART_AutoBaud: USART1 finds the baud rate of a sender by itself. USART3 plays a device with
 * an unknown rate: for each rate of a table it sends one 0x55 (upper-case U) and then a 16-byte
 * text. USART1 (auto baud mode 3, 0x55 frame) measures the bit times of the U, sets BRR itself,
 * receives the U and the text at the measured rate and compares them. One jumper: PB10 (Arduino
 * D6, USART3_TX) to PC5 (Arduino D0, USART1_RX).
 * Clocks: SYSCLK 170 MHz (fast polling: one frame at 921600 Bd = 10.9 us = 1845 CPU cycles),
 * both USART kernel clocks HSI16 = 16 MHz. Auto baud range with x16 oversampling (RM0440 40.5.9):
 * bit time 16..65535 kernel clocks = 16 MHz / 65535 .. 16 MHz / 16 = 245 Bd .. 1 MBd. The last
 * table entry (1.6 MBd, sender at x8 oversampling) is outside that range on purpose: the
 * measurement must fail (ABRE) or not complete, and the example reports it.
 * BRR after a measurement with x16 oversampling: BRR = 16 MHz / rate (e.g. 9600 Bd -> 1667).
 * Shows: USART_AutoBaudConfig with UE = 0 (between USART_InitEx and USART_Enable); the receiver
 * drained and its error flags cleared before USART_AutoBaudRequest (ABRRQ clears ABRF / ABRE and
 * restarts the measurement on the next start bit); USART_AutoBaudStatus done / error with a time
 * bound; after ABRE (which comes with RXNE and FE) the flags captured and cleared and the bad
 * frame read out, never used as data; the measured BRR read back by a direct register read (the
 * driver has no BRR getter); ES0431 2.12.3 is avoided by the driver (ABREN changes only with
 * UE = 0). */
#include "ex_board.h"

#if defined(USART3)

#define ABR_MODE_0X55 3U
#define START_BAUD 115200UL /* BRR must be non-zero before the first measurement */
#define PAYLOAD_LEN 16U
#define ABR_TIMEOUT_MS 50U      /* one frame at 1200 Bd = 8.3 ms */
#define PAYLOAD_TIMEOUT_MS 300U /* 17 frames at 1200 Bd = 142 ms */

typedef struct
{
    uint32_t baud;
    uint8_t oversampling; /* of the sender */
    uint8_t in_range;     /* 0: the measurement is expected to fail */
} Round;

static const Round g_rounds[] = {
    {1200UL, USART_OVERSAMPLING_16, 1U},   {9600UL, USART_OVERSAMPLING_16, 1U},
    {57600UL, USART_OVERSAMPLING_16, 1U},  {115200UL, USART_OVERSAMPLING_16, 1U},
    {460800UL, USART_OVERSAMPLING_16, 1U}, {921600UL, USART_OVERSAMPLING_16, 1U},
    {1600000UL, USART_OVERSAMPLING_8, 0U},
};
#define ROUNDS (sizeof(g_rounds) / sizeof(g_rounds[0]))

static const uint8_t g_payload[PAYLOAD_LEN] = {'A', 'u', 't', 'o', ' ', 'b', 'a', 'u',
                                               'd', ' ', '0', '1', '2', '3', '4', '5'};
static uint32_t g_kernel_hz;

static void Pins(void)
{
    GPIO_InitTypeDef pin;

    EX_CHECK(RCC_GpioClockEnable(GPIOB));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << 10U; /* PB10 USART3_TX */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_MEDIUM; /* 1.6 MBd edges */
    pin.pull = (uint32_t)GPIO_PULL_UP;       /* line stays idle high while USART3 is off */
    pin.alternate = 7U;                      /* AF7 = USART3 on PB10 */
    EX_CHECK(GPIO_Init(GPIOB, &pin));

    EX_CHECK(RCC_GpioClockEnable(GPIOC));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << 5U; /* PC5 USART1_RX */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.pull = (uint32_t)GPIO_PULL_UP; /* no false start bit without the jumper */
    pin.alternate = 7U;                /* AF7 = USART1 on PC5 */
    EX_CHECK(GPIO_Init(GPIOC, &pin));
}

static void Config(USART_InitExTypeDef *cfg, uint32_t baud, uint8_t oversampling, uint8_t dir)
{
    cfg->kernel_hz = g_kernel_hz;
    cfg->baudrate = baud;
    cfg->word_length = USART_WORDLENGTH_8B;
    cfg->parity = USART_PARITY_NONE;
    cfg->stop_bits = USART_STOPBITS_1;
    cfg->oversampling = oversampling;
    cfg->prescaler = USART_PRESC_DIV1;
    cfg->direction = dir;
    cfg->flow_control = USART_FLOW_NONE;
    cfg->options = 0U;
}

static void WaitReady(USART_TypeDef *usart, uint8_t need_tx)
{
    uint8_t tx_ready = 0U;
    uint8_t rx_ready = 0U;
    uint32_t t0 = Ex_Millis();

    EX_CHECK(USART_Ready(usart, &tx_ready, &rx_ready));
    while (((need_tx != 0U) ? tx_ready : rx_ready) == 0U)
    {
        if (Ex_Expired(t0, 5U) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
        EX_CHECK(USART_Ready(usart, &tx_ready, &rx_ready));
    }
}

/* USART1: receiver only, auto baud mode 3. */
static void ReceiverInit(void)
{
    USART_InitExTypeDef cfg;

    Config(&cfg, START_BAUD, USART_OVERSAMPLING_16, USART_DIR_RX);
    EX_CHECK(USART_InitEx(USART1, &cfg));
    EX_CHECK(USART_AutoBaudConfig(USART1, 1U, ABR_MODE_0X55)); /* ABREN: UE = 0 field */
    EX_CHECK(USART_Enable(USART1));
    WaitReady(USART1, 0U);
}

/* USART3: transmitter only, at the rate of this round. */
static void SenderStart(uint32_t baud, uint8_t oversampling)
{
    USART_InitExTypeDef cfg;

    EX_WAIT(USART_Disable(USART3), 20U); /* BUSY until the last frame left (8.3 ms at 1200) */
    Config(&cfg, baud, oversampling, USART_DIR_TX);
    EX_CHECK(USART_InitEx(USART3, &cfg));
    EX_CHECK(USART_Enable(USART3));
    WaitReady(USART3, 1U);
}

/* Empties the receiver and clears its error flags (a glitch while USART3 was reconfigured, the
 * rest of an earlier frame). Error flags are captured before they are cleared. */
static void DrainReceiver(void)
{
    uint32_t n;

    for (n = 0U; n < 16U; n++)
    {
        uint8_t byte = 0U;
        uint32_t errors = 0U;
        SPL_Status status = USART_TryRead(USART1, &byte);

        if (status == SPL_WOULD_BLOCK)
        {
            return;
        }
        if (status == SPL_ERR_HW)
        {
            EX_CHECK(USART_ErrorFlags(USART1, &errors));
            if (errors != 0U)
            {
                EX_CHECK(USART_ClearErrorFlags(USART1, errors));
            }
        }
        else
        {
            EX_CHECK(status); /* OK: an old byte, discarded */
        }
    }
}

/* Receives one byte, bounded. Returns 1 and *byte, or 0 on timeout / receive error. */
static uint8_t ReceiveByte(uint8_t *byte, uint32_t timeout_ms)
{
    uint32_t t0 = Ex_Millis();

    for (;;)
    {
        SPL_Status status = USART_TryRead(USART1, byte);

        if (status == SPL_OK)
        {
            return 1U;
        }
        if (status == SPL_ERR_HW)
        {
            return 0U; /* flags stay set; DrainReceiver of the next round clears them */
        }
        if (status != SPL_WOULD_BLOCK)
        {
            Ex_Fatal(status, (uint32_t)__LINE__);
        }
        if (Ex_Expired(t0, timeout_ms) != 0U)
        {
            return 0U;
        }
    }
}

/* Sends the payload with USART3 and receives it with USART1 in the same loop. Returns the number
 * of correctly received bytes. */
static uint32_t Payload(void)
{
    uint32_t sent = 0U;
    uint32_t received = 0U;
    uint32_t good = 0U;
    uint32_t t0 = Ex_Millis();

    while ((received < PAYLOAD_LEN) && (Ex_Expired(t0, PAYLOAD_TIMEOUT_MS) == 0U))
    {
        uint8_t byte = 0U;
        SPL_Status status;

        if (sent < PAYLOAD_LEN)
        {
            status = USART_TryWrite(USART3, g_payload[sent]);
            if (status == SPL_OK)
            {
                sent++;
            }
            else if (status != SPL_WOULD_BLOCK)
            {
                Ex_Fatal(status, (uint32_t)__LINE__);
            }
            else
            {
                /* TDR still full */
            }
        }
        status = USART_TryRead(USART1, &byte);
        if (status == SPL_OK)
        {
            if (byte == g_payload[received])
            {
                good++;
            }
            received++;
        }
        else if (status == SPL_ERR_HW)
        {
            break; /* framing / overrun: the measured rate does not fit; reported as short */
        }
        else if (status != SPL_WOULD_BLOCK)
        {
            Ex_Fatal(status, (uint32_t)__LINE__);
        }
        else
        {
            /* nothing received yet */
        }
    }
    return good;
}

/* One round; returns 1 when the result is the expected one. */
static uint8_t RunRound(const Round *r)
{
    uint8_t done = 0U;
    uint8_t error = 0U;
    uint8_t first = 0U;
    uint32_t t0;

    SenderStart(r->baud, r->oversampling);
    Ex_DelayMs(2U); /* idle line before the measurement */
    DrainReceiver();
    EX_CHECK(USART_AutoBaudRequest(USART1)); /* clears ABRF / ABRE, measures the next frame */

    Ex_Print("sender ");
    Ex_PrintU32(r->baud);
    Ex_Print(" Bd: ");
    EX_WAIT(USART_TryWrite(USART3, 0x55U), 5U);

    t0 = Ex_Millis();
    EX_CHECK(USART_AutoBaudStatus(USART1, &done, &error));
    while ((done == 0U) && (Ex_Expired(t0, ABR_TIMEOUT_MS) == 0U))
    {
        EX_CHECK(USART_AutoBaudStatus(USART1, &done, &error));
    }

    if ((done == 0U) || (error != 0U))
    {
        if (error != 0U)
        {
            uint32_t errors = 0U;
            uint8_t bad = 0U;
            SPL_Status status;

            /* ABRE comes with RXNE and FE (RM0440 40.8.10): capture and clear the error flags,
             * then read the bad frame out of RDR. It is not data. */
            EX_CHECK(USART_ErrorFlags(USART1, &errors));
            if (errors != 0U)
            {
                EX_CHECK(USART_ClearErrorFlags(USART1, errors));
            }
            status = USART_TryRead(USART1, &bad);
            if ((status != SPL_OK) && (status != SPL_WOULD_BLOCK) && (status != SPL_ERR_HW))
            {
                Ex_Fatal(status, (uint32_t)__LINE__);
            }
            Ex_Print("auto baud error (ABRE), flags ");
            Ex_PrintHex(errors);
        }
        else
        {
            Ex_Print("no measurement within 50 ms");
        }
        if (r->in_range != 0U)
        {
            Ex_Print("  FAILED\r\n");
            return 0U;
        }
        Ex_Print("  (out of range: expected)\r\n");
        return 1U;
    }
    else
    {
        /* No driver getter for BRR: read-only register access for display. */
        uint32_t brr = USART1->BRR;
        uint32_t good;
        uint8_t got_u = ReceiveByte(&first, 20U); /* the U itself, at the stop bit */

        good = (got_u != 0U) ? Payload() : 0U;
        Ex_Print("BRR ");
        Ex_PrintU32(brr);
        Ex_Print(" -> ");
        Ex_PrintU32((brr != 0U) ? (g_kernel_hz / brr) : 0U); /* x16: rate = f / BRR */
        Ex_Print(" Bd, U ");
        Ex_Print(((got_u != 0U) && (first == 0x55U)) ? "ok" : "BAD");
        Ex_Print(", text ");
        Ex_PrintU32(good);
        Ex_Print("/");
        Ex_PrintU32(PAYLOAD_LEN);
        if ((r->in_range != 0U) && (got_u != 0U) && (first == 0x55U) && (good == PAYLOAD_LEN))
        {
            Ex_Print("  OK\r\n");
            return 1U;
        }
        if (r->in_range != 0U)
        {
            Ex_Print("  FAILED\r\n");
            return 0U;
        }
        Ex_Print("  (out of range, measured anyway: not a valid rate)\r\n");
        return 1U;
    }
}

int main(void)
{
    uint32_t i;

    Ex_Init();
    Ex_Print("\r\nUSART_AutoBaud: USART3 sends at a table of rates, USART1 measures them; wire "
             "PB10 (D6) to PC5 (D0)\r\n");
    Ex_SystemClock170MHz();

    /* Kernel clocks first, while both USARTs are still disabled (RCC caller duty), then the bus
     * clocks. HSI16 keeps the auto baud range at 245 Bd .. 1 MBd whatever SYSCLK is. */
    EX_CHECK(RCC_SetKernelClock(RCC_KERNEL_USART1, RCC_KCLK_HSI16));
    EX_CHECK(RCC_SetKernelClock(RCC_KERNEL_USART3, RCC_KCLK_HSI16));
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_USART1));
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_USART3));
    EX_CHECK(RCC_GetUsartKernelClock(USART1, EX_HSE_HZ, &g_kernel_hz));
    Pins();
    ReceiverInit();

    for (;;)
    {
        uint32_t passed = 0U;
        uint8_t button_was = 1U;

        for (i = 0U; i < ROUNDS; i++)
        {
            passed += RunRound(&g_rounds[i]);
        }
        Ex_Print((passed == ROUNDS) ? "auto baud OK\r\n"
                                    : "auto baud FAILED (check the jumper)\r\n");
        Ex_Print("B1 = run again\r\n");

        /* Wait for a new press (user event: no time bound; the LED shows the result). */
        for (;;)
        {
            uint8_t button = Ex_ButtonPressed();

            if ((button != 0U) && (button_was == 0U))
            {
                break;
            }
            button_was = button;
            Ex_LedToggle(); /* slow blink = OK, fast blink = failed */
            Ex_DelayMs((passed == ROUNDS) ? 500U : 100U);
        }
        Ex_DelayMs(20U); /* debounce */
    }
}

#else /* USART3 */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nUSART_AutoBaud: needs a SKU with USART3 (NUCLEO-G431RB)\r\n");
    for (;;)
    {
    }
}

#endif /* USART3 */
