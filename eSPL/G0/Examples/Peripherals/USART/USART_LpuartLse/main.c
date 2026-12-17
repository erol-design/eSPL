/* SPDX-License-Identifier: MIT */
/* USART_LpuartLse: LPUART1 clocked by the 32.768 kHz LSE crystal (X2 on NUCLEO-G0B1RE), the
 * clock that keeps running in Stop mode. LPUART1 TX is PC1, RX is PC0 (AF1, morpho header); wire
 * PC1 to PC0 and every line sent comes back. Instead of the wire a 3.3 V USB-serial adapter
 * (4800 8N1) can be connected: adapter RX to PC1, adapter TX to PC0, GND to GND; typed characters
 * are then echoed.
 * Baud rate: LPUART BRR = 256 x 32768 / baud. 9600 Bd gives BRR 0x36A: in 0x301..0x3FF with a
 * fractional part, the range ES0548 2.13.1 forbids (TX bit-length jitter), and USART_InitEx
 * refuses it (SPL_ERR_PARAM at check level 0). 4800 Bd gives 0x6D4 (error 0.02 %), outside the
 * erratum range; 9600 Bd needs a faster kernel clock (HSI16).
 * Shows: backup-domain access (PWR clock + DBP) before the LSE can be started (RTC_LSEStart also
 * sets the drive level), the bounded LSE ready poll (a missing crystal never gets ready), the
 * kernel clock selection RCC_KERNEL_LPUART1 = LSE and RCC_GetUsartKernelClock reading it back for
 * USART_InitEx (LPUART BRR formula, no oversampling choice), and a polled self-test with a
 * bounded wait per frame.
 * ES0548 2.2.6: toggling PC13 disturbs the LSE crystal; this example does not touch PC13. */
#include "ex_board.h"

#if defined(LPUART1)

#define LP_BAUD 4800UL
#define LSE_DRIVE 1U /* LSEDRV medium-low; raise it if the crystal does not start */
/* one frame = 10 bits = 2.1 ms at 4800 Bd; 10 ms per character is a generous bound */
#define FRAME_TIMEOUT_MS 10U

static void LseStart(void)
{
    uint8_t ready = 0U;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_PWR));
    EX_CHECK(PWR_SetBackupAccess(1U)); /* RCC_BDCR is in the backup domain */
    /* Same drive level as Basic/ex_rtc.c, so a running LSE (kept across reset) is accepted;
     * RCC_StartOsc would leave LSEDRV at its reset value (lowest drive). */
    /* BUSY: LSEON was just cleared and LSERDY has not fallen yet (six LSE cycles): try again. */
    EX_WAIT(RTC_LSEStart(LSE_DRIVE, 0U), 10U);
    EX_WAIT_FLAG(RTC_LSEReady(&ready), ready, 3000U); /* crystal start-up can take ~2 s */
}

static void LpuartPins(void)
{
    GPIO_InitTypeDef pin;

    EX_CHECK(RCC_GpioClockEnable(GPIOC));
    GPIO_StructInit(&pin);
    pin.pins = (1UL << 0U) | (1UL << 1U); /* PC0 RX, PC1 TX */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_VERY_LOW;
    pin.pull = (uint32_t)GPIO_PULL_UP; /* RX idles high without the wire */
    pin.alternate = 1U;                /* AF1 = LPUART1 on PC0 / PC1 */
    EX_CHECK(GPIO_Init(GPIOC, &pin));
}

static void LpuartInit(void)
{
    USART_InitExTypeDef cfg;
    uint8_t tx_ready = 0U;
    uint8_t rx_ready = 0U;
    uint32_t errors = 0U;
    uint32_t t0;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_LPUART1));
    EX_CHECK(RCC_SetKernelClock(RCC_KERNEL_LPUART1, RCC_KSRC_LSE)); /* LPUART1 still disabled */
    EX_CHECK(RCC_GetUsartKernelClock(LPUART1, 0U, &cfg.kernel_hz)); /* 32768 */
    cfg.baudrate = LP_BAUD;
    cfg.word_length = USART_WORDLENGTH_8B;
    cfg.parity = USART_PARITY_NONE;
    cfg.stop_bits = USART_STOPBITS_1;
    cfg.oversampling = USART_OVERSAMPLING_16; /* LPUART has no OVER8; x16 is the only value */
    cfg.prescaler = USART_PRESC_DIV1;
    cfg.direction = (uint8_t)(USART_DIR_TX | USART_DIR_RX);
    cfg.flow_control = USART_FLOW_NONE;
    cfg.options = 0U;
    EX_CHECK(USART_InitEx(LPUART1, &cfg));
    EX_CHECK(USART_Enable(LPUART1));

    t0 = Ex_Millis();
    do
    {
        EX_CHECK(USART_Ready(LPUART1, &tx_ready, &rx_ready));
        if (Ex_Expired(t0, 5U) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
    } while ((tx_ready == 0U) || (rx_ready == 0U));

    EX_CHECK(USART_ErrorFlags(LPUART1, &errors));
    if (errors != 0U)
    {
        EX_CHECK(USART_ClearErrorFlags(LPUART1, errors));
    }
}

/* Sends text on LPUART1 and reads every character back; returns the number of mismatches. A
 * missing echo or a reception error is counted, not retried. */
static uint32_t SendAndCheck(const char *text)
{
    uint32_t bad = 0U;

    while (*text != '\0')
    {
        uint8_t back = 0U;
        uint32_t t0;
        SPL_Status status;

        EX_WAIT(USART_TryWrite(LPUART1, (uint8_t)*text), FRAME_TIMEOUT_MS);
        t0 = Ex_Millis();
        status = USART_TryRead(LPUART1, &back);
        while ((status == SPL_WOULD_BLOCK) && (Ex_Expired(t0, FRAME_TIMEOUT_MS) == 0U))
        {
            status = USART_TryRead(LPUART1, &back);
        }
        if (status == SPL_ERR_HW)
        {
            uint32_t errors = 0U;

            EX_CHECK(USART_ErrorFlags(LPUART1, &errors));
            EX_CHECK(USART_ClearErrorFlags(LPUART1, errors));
            Ex_Print("[rx error flags ");
            Ex_PrintHex(errors);
            Ex_Print("]");
            bad++;
        }
        else if (status == SPL_WOULD_BLOCK)
        {
            bad++; /* no echo within the bound: wire missing */
        }
        else if (status != SPL_OK)
        {
            Ex_Fatal(status, (uint32_t)__LINE__);
        }
        else if (back != (uint8_t)*text)
        {
            bad++;
        }
        else
        {
            EX_WAIT(USART_TryWrite(EX_CONSOLE, back), 5U); /* show what came back */
        }
        text++;
    }
    return bad;
}

int main(void)
{
    uint32_t kernel_hz = 0U;
    uint32_t bad;

    Ex_Init();
    Ex_Print("\r\nUSART_LpuartLse: LPUART1 on LSE, 4800 Bd, wire PC1 (TX) to PC0 (RX)\r\n");
    LseStart();
    LpuartPins();
    LpuartInit();
    EX_CHECK(RCC_GetUsartKernelClock(LPUART1, 0U, &kernel_hz));
    Ex_Print("LPUART1 kernel clock ");
    Ex_PrintU32(kernel_hz);
    Ex_Print(" Hz\r\nechoed: ");

    bad = SendAndCheck("The quick brown fox jumps over the lazy dog 0123456789");
    Ex_Print((bad == 0U) ? "\r\nself-test OK\r\n" : "\r\nself-test FAILED, bad characters: ");
    if (bad != 0U)
    {
        Ex_PrintU32(bad);
        Ex_Print("\r\n");
    }
    Ex_Print("now echoing LPUART1 input (adapter at 4800 8N1)\r\n");

    for (;;)
    {
        uint8_t byte = 0U;
        SPL_Status status = USART_TryRead(LPUART1, &byte);

        if (status == SPL_OK)
        {
            EX_WAIT(USART_TryWrite(LPUART1, byte), FRAME_TIMEOUT_MS);
            EX_WAIT(USART_TryWrite(EX_CONSOLE, byte), 5U);
        }
        else if (status == SPL_ERR_HW)
        {
            uint32_t errors = 0U;

            EX_CHECK(USART_ErrorFlags(LPUART1, &errors));
            EX_CHECK(USART_ClearErrorFlags(LPUART1, errors));
            Ex_Print("\r\n[LPUART1 rx error flags ");
            Ex_PrintHex(errors); /* bit0 PE, bit1 FE, bit2 NE, bit3 ORE */
            Ex_Print("]\r\n");
        }
        else if (status != SPL_WOULD_BLOCK)
        {
            Ex_Fatal(status, (uint32_t)__LINE__);
        }
        else
        {
            /* nothing received */
        }
    }
}

#else /* LPUART1 */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nUSART_LpuartLse: needs a SKU with LPUART1\r\n");
    for (;;)
    {
    }
}

#endif /* LPUART1 */
