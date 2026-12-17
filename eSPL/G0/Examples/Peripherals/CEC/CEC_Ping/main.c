/* SPDX-License-Identifier: MIT */
/* CEC_Ping: HDMI-CEC polling messages. The board takes logical address 4 (playback device 1) and
 * sends a polling message (a header-only message, initiator 4 -> destination n) to every other
 * logical address 0..14. A device that owns address n acknowledges the header (ACK); otherwise
 * the ACK bit stays high and the controller reports TXACKE (NACK, "no device"). The scan repeats
 * when the user button B1 is pressed.
 *
 * Pin: CEC on PB10, AF0, open drain (morpho header). The CEC line is open drain with a pull-up to
 * 3.3 V (HDMI: 27 kOhm); the internal pull-up of PB10 is enabled so that the example also runs on
 * an open pin (then every address answers NACK). Connect the HDMI CEC line (HDMI pin 13) and GND
 * (pin 17) of a TV / player to see ACKs.
 *
 * Shows: caller duties of the CEC driver: bus clock, kernel clock HSI16 / 488 = 32.8 kHz (CEC bit
 * timing is derived from it), pin as open-drain AF; listen mode (LSTN = 1) is mandatory (errata
 * ES0548 2.18.1, CEC_Config refuses LSTN = 0); a one-byte message is started with last = 1
 * (TXEOM before TXSOM); the end is polled with CEC_TxComplete, and a TX error comes back as
 * SPL_ERR_HW with the flags still set: the example reads them (CEC_GetFlags), reports NACK for
 * TXACKE, and clears them (CEC_ClearFlags) before the next message. Any other TX error (TXERR,
 * TXUDR) stops the example. Retries and the message layer are the caller's (none here). */
#include "ex_board.h"

#if SPL_G0_HAS_CEC

#define OWN_ADDRESS 4U
#define PING_TIMEOUT_MS 200U /* start bit 4.5 ms + 10 bits x 2.4 ms + signal free time */

static void CecPin(void)
{
    GPIO_InitTypeDef pin;

    EX_CHECK(RCC_GpioClockEnable(GPIOB));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << 10U; /* PB10 = CEC */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_OPEN_DRAIN;
    pin.speed = (uint32_t)GPIO_SPEED_LOW;
    pin.pull = (uint32_t)GPIO_PULL_UP;
    pin.alternate = 0U; /* AF0 = CEC */
    EX_CHECK(GPIO_Init(GPIOB, &pin));
}

static void CecSetup(void)
{
    CEC_ConfigTypeDef cfg = {0};

    CecPin();
    EX_CHECK(RCC_SetKernelClock(RCC_KERNEL_CEC, RCC_KSRC_HSI16_DIV488));
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_CEC));
    EX_CHECK(CEC_Disable()); /* CFGR / IER writable only with CECEN = 0 */
    cfg.own_addresses = (uint16_t)(1U << OWN_ADDRESS);
    cfg.listen = 1U;      /* errata: normal receive mode can miss messages */
    cfg.signal_free = 0U; /* hardware signal free time rule */
    EX_CHECK(CEC_Config(&cfg));
    EX_CHECK(CEC_InterruptConfig(0U)); /* polled */
    EX_CHECK(CEC_Enable());
}

/* 1 = ACK, 0 = NACK. */
static uint8_t Ping(uint8_t destination)
{
    uint32_t flags = 0U;
    uint32_t t0;
    uint8_t done = 0U;
    SPL_Status st;

    EX_CHECK(CEC_GetFlags(&flags));
    if ((flags & CEC_TX_ERRORS) != 0U)
    {
        EX_CHECK(CEC_ClearFlags(flags & CEC_TX_ERRORS)); /* left by the previous message */
    }
    EX_WAIT(CEC_StartMessage((uint8_t)((OWN_ADDRESS << 4U) | destination), 1U), 50U);
    t0 = Ex_Millis();
    for (;;)
    {
        st = CEC_TxComplete(&done);
        if ((st != SPL_OK) || (done != 0U))
        {
            break;
        }
        if (Ex_Expired(t0, PING_TIMEOUT_MS) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
    }
    if (st == SPL_ERR_HW)
    {
        EX_CHECK(CEC_GetFlags(&flags));
        if ((flags & CEC_TX_ERRORS) != CEC_ISR_TXACKE)
        {
            Ex_Print("TX error flags ");
            Ex_PrintHex(flags);
            Ex_Print("\r\n");
            Ex_Fatal(st, (uint32_t)__LINE__); /* TXERR / TXUDR: line or timing problem */
        }
        EX_CHECK(CEC_ClearFlags(CEC_ISR_TXACKE));
        return 0U;
    }
    EX_CHECK(st);
    return 1U;
}

static void Scan(void)
{
    uint32_t found = 0U;
    uint8_t a;

    for (a = 0U; a < 15U; a++)
    {
        if (a == OWN_ADDRESS)
        {
            continue;
        }
        Ex_Print("  address ");
        Ex_PrintU32(a);
        if (Ping(a) != 0U)
        {
            Ex_Print(": ACK\r\n");
            found++;
        }
        else
        {
            Ex_Print(": NACK\r\n");
        }
    }
    Ex_Print("devices found: ");
    Ex_PrintU32(found);
    Ex_Print(" (press B1 to scan again)\r\n");
}

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nCEC_Ping: polling messages from logical address 4, CEC on PB10\r\n");
    CecSetup();
    Scan();

    for (;;)
    {
        if (Ex_ButtonPressed() != 0U)
        {
            Scan();
            while (Ex_ButtonPressed() != 0U)
            {
            }
        }
        Ex_LedToggle(); /* 2 Hz blink: idle, waiting for B1 */
        Ex_DelayMs(250U);
    }
}

#else /* SPL_G0_HAS_CEC */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nCEC_Ping: needs a SKU with CEC (STM32G071 / G081 / G0B1 / G0C1)\r\n");
    for (;;)
    {
    }
}

#endif /* SPL_G0_HAS_CEC */
