/* SPDX-License-Identifier: MIT */
/* SPI_FlashJedecId: talks to an external SPI NOR flash (W25Qxx, MX25Lxx, GD25Qxx, IS25LPxx, AT25,
 * ...): wakes it from deep power-down (0xAB), reads the JEDEC ID (0x9F: manufacturer, memory type,
 * capacity code), the status register 1 (0x05) and the first 16 bytes (0x03 read). Read-only: the
 * flash content is never changed.
 * Wiring on NUCLEO-G431RB (3.3 V flash module):
 *   PB3  (Arduino D3)  SPI1_SCK  AF5 -> CLK
 *   PA7  (Arduino D11) SPI1_MOSI AF5 -> DI  (IO0)
 *   PA6  (Arduino D12) SPI1_MISO AF5 <- DO  (IO1)
 *   PB6  (Arduino D10) GPIO          -> /CS
 *   3V3 and GND; /WP and /HOLD high (most modules pull them up).
 * SCK is on PB3 because the Arduino SCK pin D13 (PA5) is the LED LD2.
 * SPI1: 8-bit frames, mode 0, MSB first, PCLK2 16 MHz / 16 = 1 MHz, software NSS.
 * Shows: software slave select (the driver's caller duty with SPI_NSS_SOFT: /CS is a GPIO, high
 * before SPI_Enable and low only around one command, CCL-2 SPI-04b/04c), the full-duplex rule
 * "one read per written frame" also for the dummy bytes that clock data in (CCL-2 SPI-06b), /CS
 * raised only after the last frame was read (its last bit is then on the wire), the device ID
 * checked and an answer of all 0x00 / 0xFF reported as "no flash" instead of being decoded (CCL-2
 * SPI-14a/14b), and SPI_Enable(0) BUSY until the last frame has left. */
#include "ex_board.h"

#define CS_PORT GPIOB
#define CS_PIN 6U
#define CMD_RELEASE_PD 0xABU
#define CMD_JEDEC_ID 0x9FU
#define CMD_READ_SR1 0x05U
#define CMD_READ 0x03U
#define DUMMY 0xFFU
#define DUMP_LEN 16U

static void SpiPins(void)
{
    GPIO_InitTypeDef pin;

    /* /CS first, as an output at the inactive level (written before MODER: no low glitch). */
    EX_CHECK(RCC_GpioClockEnable(CS_PORT));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << CS_PIN;
    pin.mode = (uint32_t)GPIO_MODE_OUTPUT;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_HIGH;
    pin.initial_level = 1U;
    EX_CHECK(GPIO_Init(CS_PORT, &pin));

    EX_CHECK(RCC_GpioClockEnable(GPIOB));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << 3U; /* PB3 SCK */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_HIGH;
    pin.pull = (uint32_t)GPIO_NO_PULL;
    pin.alternate = 5U; /* AF5 = SPI1 */
    EX_CHECK(GPIO_Init(GPIOB, &pin));

    EX_CHECK(RCC_GpioClockEnable(GPIOA));
    GPIO_StructInit(&pin);
    pin.pins = (1UL << 6U) | (1UL << 7U); /* PA6 MISO, PA7 MOSI */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_HIGH;
    pin.pull = (uint32_t)GPIO_PULL_UP; /* MISO reads 0xFF when no flash drives it */
    pin.alternate = 5U;                /* AF5 = SPI1 */
    EX_CHECK(GPIO_Init(GPIOA, &pin));
}

static void Select(uint8_t active)
{
    /* active = /CS low */
    EX_CHECK(GPIO_Write(CS_PORT, (uint16_t)(1U << CS_PIN), (uint8_t)((active != 0U) ? 0U : 1U)));
}

/* One full-duplex frame: write, then read the frame clocked in meanwhile (8 bit at 1 MHz = 8 us;
 * the 5 ms bound only catches a dead peripheral). */
static uint8_t Exchange(uint8_t out)
{
    uint8_t in = 0U;

    EX_WAIT(SPI_TryWrite8(SPI1, out), 5U);
    EX_WAIT(SPI_TryRead8(SPI1, &in), 5U);
    return in;
}

static void PrintBytes(const uint8_t *data, uint32_t len)
{
    static const char hex[] = "0123456789ABCDEF";
    uint32_t i;

    for (i = 0U; i < len; i++)
    {
        char text[4];

        text[0] = ' ';
        text[1] = hex[data[i] >> 4U];
        text[2] = hex[data[i] & 0x0FU];
        text[3] = '\0';
        Ex_Print(text);
    }
    Ex_Print("\r\n");
}

int main(void)
{
    SPI_ConfigTypeDef cfg = {0};
    uint8_t id[3];
    uint8_t data[DUMP_LEN];
    uint8_t status;
    uint32_t i;

    Ex_Init();
    Ex_Print("\r\nSPI_FlashJedecId: SPI NOR flash on SPI1 (PB3 SCK, PA7 MOSI, PA6 MISO, PB6 CS)"
             "\r\n");
    SpiPins();

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_SPI1));
    cfg.mode = SPI_MODE_MASTER;
    cfg.data_bits = 8U;
    cfg.cpol = 0U; /* mode 0; SPI NOR flashes accept mode 0 and mode 3 */
    cfg.cpha = 0U;
    cfg.lsb_first = 0U;
    cfg.prescaler = 3U; /* PCLK2 / (2 << 3) = 16 MHz / 16 = 1 MHz */
    cfg.nss = SPI_NSS_SOFT;
    cfg.nss_pulse = 0U;
    cfg.frame_format = SPI_FRAME_MOTOROLA;
    cfg.direction = SPI_DIR_FULL_DUPLEX;
    cfg.crc_enable = 0U;
    EX_CHECK(SPI_Init(SPI1, &cfg));
    EX_CHECK(SPI_Enable(SPI1, 1U)); /* /CS is high: the flash ignores the clock line */

    /* Release from deep power-down: harmless when the flash is awake; tRES1 is a few us. */
    Select(1U);
    (void)Exchange(CMD_RELEASE_PD);
    Select(0U);
    Ex_DelayMs(1U);

    Select(1U);
    (void)Exchange(CMD_JEDEC_ID); /* the byte clocked in with the command is meaningless */
    for (i = 0U; i < 3U; i++)
    {
        id[i] = Exchange(DUMMY);
    }
    Select(0U); /* last frame already read: its clock edges are done */

    Ex_Print("JEDEC ID: manufacturer ");
    Ex_PrintHex(id[0]);
    Ex_Print(", type ");
    Ex_PrintHex(id[1]);
    Ex_Print(", capacity code ");
    Ex_PrintHex(id[2]);
    Ex_Print("\r\n");

    if (((id[0] == 0x00U) && (id[1] == 0x00U) && (id[2] == 0x00U)) ||
        ((id[0] == 0xFFU) && (id[1] == 0xFFU) && (id[2] == 0xFFU)))
    {
        Ex_Print("no flash answered (check wiring, /CS and 3.3 V supply)\r\n");
    }
    else
    {
        if ((id[2] >= 0x10U) && (id[2] <= 0x1FU))
        {
            Ex_Print("capacity 2^code bytes = ");
            Ex_PrintU32((1UL << id[2]) / 1024UL);
            Ex_Print(" KiB\r\n");
        }
        else
        {
            Ex_Print("capacity code not in the 2^n form\r\n");
        }

        Select(1U);
        (void)Exchange(CMD_READ_SR1);
        status = Exchange(DUMMY);
        Select(0U);
        Ex_Print("status register 1: ");
        Ex_PrintHex(status);
        Ex_Print(((status & 0x01U) != 0U) ? " (busy)\r\n" : " (idle)\r\n");

        Select(1U);
        (void)Exchange(CMD_READ);
        (void)Exchange(0x00U); /* 24-bit address 0x000000, MSB first */
        (void)Exchange(0x00U);
        (void)Exchange(0x00U);
        for (i = 0U; i < DUMP_LEN; i++)
        {
            data[i] = Exchange(DUMMY);
        }
        Select(0U);
        Ex_Print("first 16 bytes:");
        PrintBytes(data, DUMP_LEN);
    }

    EX_WAIT(SPI_Enable(SPI1, 0U), 5U); /* master: BUSY until the last frame has left */

    for (;;)
    {
        Ex_LedToggle();
        Ex_DelayMs(500U);
    }
}
