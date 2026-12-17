/* SPDX-License-Identifier: MIT */
/* USART_AutoBaud: the console finds the terminal's baud rate by itself. After the banner (sent at
 * 115200) set the terminal to any rate between 1200 and 115200 Bd (8N1) and type an upper-case U
 * (0x55): USART2 measures the bit times of that character, sets BRR, and from then on talks at the
 * terminal's rate. The example prints the measured BRR and the baud rate it gives, then echoes.
 * Press the user button (B1) to measure again, e.g. after changing the terminal rate.
 * Console re-init (this example is about the console): USART2 (ST-LINK virtual COM port,
 * PA2 / PA3), kernel clock PCLK 16 MHz, x16 oversampling, auto baud mode 3 (0x55 frame).
 * Auto baud exists on FULL USART instances only: USART2 is FULL on G07x / G0Bx; on G03x / G05x
 * (BASIC USART2) the example prints that it needs another SKU.
 * Shows: USART_AutoBaudConfig with UE = 0 (between USART_InitEx and USART_Enable), the waiting
 * for a user event without a time bound (the LED blinks meanwhile; nothing is stuck),
 * USART_AutoBaudStatus done / error, an error reported and a new measurement requested only on
 * the user's next U (USART_AutoBaudRequest), and the new BRR read back (no driver getter: a
 * read-only register access for display). */
#include "ex_board.h"

#if SPL_G0_USART2_FULL

#define ABR_MODE_0X55 3U

static uint32_t g_kernel_hz;

static void ConsoleAutoBaudInit(void)
{
    USART_InitExTypeDef cfg;
    uint8_t tx_ready = 0U;
    uint8_t rx_ready = 0U;
    uint32_t t0;

    EX_WAIT(USART_Disable(EX_CONSOLE), 10U); /* banner fully sent before UE = 0 */
    EX_CHECK(RCC_GetUsartKernelClock(EX_CONSOLE, 0U, &g_kernel_hz));
    cfg.kernel_hz = g_kernel_hz;
    cfg.baudrate = EX_CONSOLE_BAUD; /* start value until the first measurement */
    cfg.word_length = USART_WORDLENGTH_8B;
    cfg.parity = USART_PARITY_NONE;
    cfg.stop_bits = USART_STOPBITS_1;
    cfg.oversampling = USART_OVERSAMPLING_16;
    cfg.prescaler = USART_PRESC_DIV1;
    cfg.direction = (uint8_t)(USART_DIR_TX | USART_DIR_RX);
    cfg.flow_control = USART_FLOW_NONE;
    cfg.options = 0U;
    EX_CHECK(USART_InitEx(EX_CONSOLE, &cfg));
    EX_CHECK(USART_AutoBaudConfig(EX_CONSOLE, 1U, ABR_MODE_0X55)); /* ABREN: UE = 0 field */
    EX_CHECK(USART_Enable(EX_CONSOLE));

    t0 = Ex_Millis();
    do
    {
        EX_CHECK(USART_Ready(EX_CONSOLE, &tx_ready, &rx_ready));
        if (Ex_Expired(t0, 5U) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
    } while ((tx_ready == 0U) || (rx_ready == 0U));
}

/* Waits for the 0x55 measurement (user event: no time bound, the LED blinks). Returns 1 when it
 * succeeded; 0 after an error, which is reported. */
static uint8_t WaitMeasurement(void)
{
    uint32_t t0 = Ex_Millis();
    uint8_t done = 0U;
    uint8_t error = 0U;

    while (done == 0U)
    {
        EX_CHECK(USART_AutoBaudStatus(EX_CONSOLE, &done, &error));
        if (Ex_Expired(t0, 250U) != 0U)
        {
            Ex_LedToggle();
            t0 = Ex_Millis();
        }
    }
    if (error != 0U)
    {
        uint32_t errors = 0U;
        uint8_t garbled = 0U;
        SPL_Status status;

        /* Rate out of range or not a 0x55 frame. BRR may be corrupted (RM0444 33.5.9), so the
         * terminal may show this message garbled. ABRE comes with RXNE and FE: capture and clear
         * the error flags, then read the bad frame out of RDR (it is not data), else the next U
         * overruns the receiver. */
        EX_CHECK(USART_ErrorFlags(EX_CONSOLE, &errors));
        if (errors != 0U)
        {
            EX_CHECK(USART_ClearErrorFlags(EX_CONSOLE, errors));
        }
        status = USART_TryRead(EX_CONSOLE, &garbled);
        /* ERR_HW here: a new error after the clear; it stays set and Ex_GetChar reports it. */
        if ((status != SPL_OK) && (status != SPL_WOULD_BLOCK) && (status != SPL_ERR_HW))
        {
            Ex_Fatal(status, (uint32_t)__LINE__);
        }
        Ex_Print("\r\n[auto baud error: type U again]\r\n");
        return 0U;
    }
    return 1U;
}

static void PrintResult(void)
{
    uint32_t brr = EX_CONSOLE->BRR; /* read-only, no driver getter */

    Ex_Led(1U);
    Ex_Print("\r\nauto baud: BRR ");
    Ex_PrintHex(brr);
    Ex_Print(" -> ");
    Ex_PrintU32((brr != 0U) ? (g_kernel_hz / brr) : 0U); /* x16: baud = f / BRR */
    Ex_Print(" Bd. Type, it is echoed; B1 = measure again\r\n> ");
}

int main(void)
{
    uint8_t button_was = 0U;

    Ex_Init();
    Ex_Print("\r\nUSART_AutoBaud: set the terminal to any rate 1200..115200 8N1, then type U\r\n");
    ConsoleAutoBaudInit();

    for (;;)
    {
        if (WaitMeasurement() != 0U)
        {
            PrintResult();
            for (;;)
            {
                uint8_t byte = 0U;
                uint8_t button = Ex_ButtonPressed();

                if (Ex_GetChar(&byte) != 0U) /* reports RX errors itself */
                {
                    EX_WAIT(USART_TryWrite(EX_CONSOLE, byte), 20U); /* 1 frame at 1200 Bd: 8 ms */
                }
                if ((button != 0U) && (button_was == 0U))
                {
                    button_was = button;
                    break;
                }
                button_was = button;
            }
            Ex_Print("\r\nnew measurement: change the terminal rate if you like, then type U\r\n");
        }
        EX_CHECK(USART_AutoBaudRequest(EX_CONSOLE)); /* ABRRQ: clears ABRF / ABRE, next frame */
    }
}

#else /* SPL_G0_USART2_FULL */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nUSART_AutoBaud: needs a SKU with a FULL USART2 (auto baud)\r\n");
    for (;;)
    {
    }
}

#endif /* SPL_G0_USART2_FULL */
