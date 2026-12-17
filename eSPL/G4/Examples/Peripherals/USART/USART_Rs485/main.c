/* SPDX-License-Identifier: MIT */
/* USART_Rs485: RS485 driver-enable (DE) output of USART1, checked without a transceiver. The
 * USART drives DE on PA12 (morpho connector, AF7 = USART1_RTS_DE) high from DEAT before the
 * start bit until DEDT after the last stop bit; an RS485 transceiver (e.g. MAX3485: DE and /RE
 * tied to this pin) switches its driver with it. Here the jumper PC4 (Arduino D1, TX) to PC5
 * (Arduino D0, RX) plays the bus echo a half-duplex transceiver gives, and the example samples
 * the DE pin itself (the input data register follows the pin also in alternate-function mode).
 * USART1: 9600 8N1 (one bit = 104 us, slow enough to sample DE by polling), x16 oversampling,
 * kernel clock PCLK2 = 16 MHz, DEAT = DEDT = 16 sample times = 16 x 104 us / 16 = 1 bit time,
 * DE active high.
 * Shows: USART_DriverEnableConfig with UE = 0 (after USART_InitEx, which clears DEM / DEAT /
 * DEDT, and before USART_Enable), no RTS flow control (RTS and DE share the pin), the DE pin in
 * its alternate function with a pull-down (caller duty: the transceiver stays a receiver while
 * the MCU resets), DE low before and after the frame and high during it, USART_TxComplete as the
 * point where the line is released (DE drops DEDT later), and the reception of the own frame
 * (a half-duplex bus always echoes: the caller filters it, CCL-2 UART-04). */
#include "ex_board.h"

#define BAUD 9600UL
#define DE_TIME 16U /* sample times (1/16 bit with x16 oversampling) */
#define DE_PORT GPIOA
#define DE_PIN 12U
#define FRAME_LEN 8U

static void Rs485Pins(void)
{
    GPIO_InitTypeDef pin;

    EX_CHECK(RCC_GpioClockEnable(GPIOC));
    GPIO_StructInit(&pin);
    pin.pins = (1UL << 4U) | (1UL << 5U); /* PC4 TX, PC5 RX */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_LOW;
    pin.pull = (uint32_t)GPIO_PULL_UP;
    pin.alternate = 7U; /* AF7 = USART1 */
    EX_CHECK(GPIO_Init(GPIOC, &pin));

    EX_CHECK(RCC_GpioClockEnable(DE_PORT));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << DE_PIN;
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_LOW;
    pin.pull = (uint32_t)GPIO_PULL_DOWN; /* transceiver stays a receiver while the MCU resets */
    pin.alternate = 7U;                  /* AF7 = USART1_RTS_DE on PA12 */
    EX_CHECK(GPIO_Init(DE_PORT, &pin));
}

static void Rs485Init(void)
{
    USART_InitExTypeDef cfg;
    uint8_t tx_ready = 0U;
    uint8_t rx_ready = 0U;
    uint32_t errors = 0U;
    uint32_t t0;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_USART1));
    EX_CHECK(RCC_GetUsartKernelClock(USART1, EX_HSE_HZ, &cfg.kernel_hz));
    cfg.baudrate = BAUD;
    cfg.word_length = USART_WORDLENGTH_8B;
    cfg.parity = USART_PARITY_NONE;
    cfg.stop_bits = USART_STOPBITS_1;
    cfg.oversampling = USART_OVERSAMPLING_16;
    cfg.prescaler = USART_PRESC_DIV1;
    cfg.direction = (uint8_t)(USART_DIR_TX | USART_DIR_RX);
    cfg.flow_control = USART_FLOW_NONE; /* RTS and DE share the pin: no RTS flow control */
    cfg.options = 0U;
    EX_CHECK(USART_InitEx(USART1, &cfg));
    /* After InitEx (which clears DEM / DEAT / DEDT) and before USART_Enable: UE = 0 fields. */
    EX_CHECK(USART_DriverEnableConfig(USART1, 1U, 0U, DE_TIME, DE_TIME));
    EX_CHECK(USART_Enable(USART1));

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

    EX_CHECK(USART_ErrorFlags(USART1, &errors));
    if (errors != 0U)
    {
        EX_CHECK(USART_ClearErrorFlags(USART1, errors));
    }
}

static uint8_t DeLevel(void)
{
    uint16_t value = 0U;

    EX_CHECK(GPIO_Read(DE_PORT, (uint16_t)(1U << DE_PIN), &value));
    return (value != 0U) ? 1U : 0U;
}

int main(void)
{
    /* A Modbus RTU request (read 2 holding registers at 0x0010 of slave 1) as sample frame. */
    static const uint8_t frame[FRAME_LEN] = {0x01U, 0x03U, 0x00U, 0x10U,
                                             0x00U, 0x02U, 0xC5U, 0xCEU};
    uint8_t echo[FRAME_LEN] = {0U};
    uint32_t de_high = 0U;
    uint32_t de_low = 0U;
    uint32_t rx_errors = 0U;
    uint32_t n_tx = 0U;
    uint32_t n_rx = 0U;
    uint32_t mismatches = 0U;
    uint8_t de_before;
    uint8_t de_after;
    uint8_t complete = 0U;
    uint8_t ok;
    uint32_t t0;
    uint32_t i;

    Ex_Init();
    Ex_Print("\r\nUSART_Rs485: USART1 DE on PA12, wire PC4 (D1) to PC5 (D0)\r\n");
    Rs485Pins();
    Rs485Init();

    de_before = DeLevel();
    EX_CHECK(USART_ClearTxComplete(USART1)); /* TC = 1 while idle: start the new frame clean */

    /* Send the frame, collect the echo and sample DE while the transmitter is busy (TC = 0).
     * 8 frames at 9600 Bd = 8.3 ms; bound 50 ms. */
    t0 = Ex_Millis();
    while ((n_rx < FRAME_LEN) && (Ex_Expired(t0, 50U) == 0U))
    {
        SPL_Status status;
        uint8_t byte = 0U;

        if (n_tx < FRAME_LEN)
        {
            status = USART_TryWrite(USART1, frame[n_tx]);
            if (status == SPL_OK)
            {
                n_tx++;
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
        EX_CHECK(USART_TxComplete(USART1, &complete));
        if ((n_tx != 0U) && (complete == 0U))
        {
            if (DeLevel() != 0U)
            {
                de_high++;
            }
            else
            {
                de_low++;
            }
        }
        status = USART_TryRead(USART1, &byte);
        if (status == SPL_OK)
        {
            echo[n_rx] = byte;
            n_rx++;
        }
        else if (status == SPL_ERR_HW)
        {
            uint32_t errors = 0U;

            EX_CHECK(USART_ErrorFlags(USART1, &errors)); /* capture before clearing */
            if (errors != 0U)
            {
                EX_CHECK(USART_ClearErrorFlags(USART1, errors));
            }
            rx_errors++;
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
    /* Line released at TC; DE follows DEDT (one bit = 104 us) later. */
    EX_WAIT_FLAG(USART_TxComplete(USART1, &complete), complete, 20U);
    EX_CHECK(USART_ClearTxComplete(USART1));
    Ex_DelayMs(2U);
    de_after = DeLevel();

    for (i = 0U; i < FRAME_LEN; i++)
    {
        if (echo[i] != frame[i])
        {
            mismatches++;
        }
    }

    Ex_Print("DE before frame: ");
    Ex_PrintU32(de_before);
    Ex_Print(", during frame high/low samples: ");
    Ex_PrintU32(de_high);
    Ex_Print(" / ");
    Ex_PrintU32(de_low);
    Ex_Print(", after frame: ");
    Ex_PrintU32(de_after);
    Ex_Print("\r\necho: ");
    Ex_PrintU32(n_rx);
    Ex_Print(" of ");
    Ex_PrintU32(FRAME_LEN);
    Ex_Print(" bytes, mismatches ");
    Ex_PrintU32(mismatches);
    Ex_Print(", rx errors ");
    Ex_PrintU32(rx_errors);
    Ex_Print("\r\n");

    /* A low sample in the first microseconds after the first TDR write (before DE is driven)
     * is possible; more than 1 % of the samples low means DE is not working. */
    ok =
        ((de_before == 0U) && (de_after == 0U) && (de_high != 0U) && ((de_low * 100U) <= de_high) &&
         (n_rx == FRAME_LEN) && (mismatches == 0U) && (rx_errors == 0U))
            ? 1U
            : 0U;
    Ex_Print((ok != 0U) ? "RS485 DE test OK\r\n" : "RS485 DE test FAILED\r\n");

    for (;;)
    {
        Ex_LedToggle(); /* slow blink = OK, fast blink = failed */
        Ex_DelayMs((ok != 0U) ? 1000U : 100U);
    }
}
