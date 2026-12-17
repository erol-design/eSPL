/* SPDX-License-Identifier: MIT */
/* SPI_DmaLoopback: SPI2 master, full duplex, 16-bit frames, 256 frames moved by DMA in both
 * directions at 2 MHz. One jumper loops MOSI to MISO: PB15 (SPI2_MOSI) to PB14 (SPI2_MISO), both
 * on the morpho connector CN10; SCK is PB13 (not wired, scope probe optional). Every frame sent
 * must come back. Pins as on the bench test T40 (Examples/G431_HwTest/hwtest_spi.c), all AF5.
 *   DMA1 channel 1  SPI2_DR -> rx[]  DMAMUX request 12 (SPI2_RX), priority high
 *   DMA1 channel 2  tx[] -> SPI2_DR  DMAMUX request 13 (SPI2_TX), priority low
 * (RM0440 Table 93.) SPI2: mode 0, MSB first, PCLK1 16 MHz / 8 = 2 MHz, software NSS (no slave
 * select needed). 256 frames x 16 bit / 2 MHz = 2.05 ms.
 * Shows: the RM0440 42.5.9 order the driver documents (RXDMAEN, DMA channels on, TXDMAEN, SPE;
 * stop: DMA channels off, SPI_Enable(0) BUSY until the last frame, then the DMA enables off),
 * the G4 clock duty "DMA1 and DMAMUX1 are two RCC enables", one length value for both channel
 * counters (CCL-2 SPI-11b), 16-bit frames with 16-bit DMA items, a higher DMA priority for
 * reception (an RX frame left waiting overruns, a TX frame waiting only slows the clock),
 * completion and transfer errors by polling DMA_Flags with a time bound, and SPI_GetErrors after
 * the transfer. */
#include "ex_board.h"

#define FRAMES 256U
#define REQ_SPI2_RX 12U /* RM0440 Table 93 */
#define REQ_SPI2_TX 13U
/* Channel flag nibble of DMA_Flags / DMA_ClearFlags (only GIF has a name in stm32g4_dma.h). */
#define DMA_TCIF 0x2U
#define DMA_TEIF 0x8U

#define RX_CH DMA1_Channel1
#define TX_CH DMA1_Channel2

static uint16_t g_tx[FRAMES];
static uint16_t g_rx[FRAMES];

static void SpiPins(void)
{
    GPIO_InitTypeDef pin;

    EX_CHECK(RCC_GpioClockEnable(GPIOB));
    GPIO_StructInit(&pin);
    pin.pins = (1UL << 13U) | (1UL << 14U) | (1UL << 15U); /* PB13 SCK, PB14 MISO, PB15 MOSI */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_HIGH;
    pin.pull = (uint32_t)GPIO_PULL_DOWN; /* MISO reads 0 without the jumper, not noise */
    pin.alternate = 5U;                  /* AF5 = SPI2 on PB13..PB15 */
    EX_CHECK(GPIO_Init(GPIOB, &pin));
}

static void DmaChannel(DMA_Channel_TypeDef *ch, uint8_t request, uint16_t *buffer,
                       uint32_t direction, uint8_t priority)
{
    DMA_InitTypeDef cfg;

    cfg.peripheral_address = (uint32_t)&SPI2->DR;
    cfg.memory_address = (uint32_t)buffer;
    cfg.direction = direction;
    cfg.count = (uint16_t)FRAMES; /* same length for both channels (CCL-2 SPI-11b) */
    cfg.peripheral_width = 1U;    /* 16 bit: one DR access per 16-bit frame */
    cfg.memory_width = 1U;
    cfg.peripheral_increment = 0U;
    cfg.memory_increment = 1U;
    cfg.circular = 0U;
    cfg.priority = priority;
    EX_CHECK(DMA_Init(ch, &cfg));
    EX_CHECK(DMAMUX_SetRequest(ch, request)); /* channel still disabled: allowed */
    EX_CHECK(DMA_ClearFlags(ch, 0xFU));       /* channel off: GIF may be cleared too */
}

/* Polls both channels until TC or TE; returns 1 when both completed. */
static uint8_t WaitBoth(uint32_t timeout_ms)
{
    uint32_t t0 = Ex_Millis();
    uint8_t rx_flags = 0U;
    uint8_t tx_flags = 0U;

    for (;;)
    {
        EX_CHECK(DMA_Flags(RX_CH, &rx_flags));
        EX_CHECK(DMA_Flags(TX_CH, &tx_flags));
        if (((rx_flags | tx_flags) & DMA_TEIF) != 0U)
        {
            Ex_Print("DMA transfer error\r\n"); /* bus error: bad address or buffer */
            return 0U;
        }
        if (((rx_flags & DMA_TCIF) != 0U) && ((tx_flags & DMA_TCIF) != 0U))
        {
            return 1U;
        }
        if (Ex_Expired(t0, timeout_ms) != 0U)
        {
            Ex_Print("DMA timeout\r\n");
            return 0U;
        }
    }
}

int main(void)
{
    SPI_ConfigTypeDef cfg = {0};
    uint32_t spi_errors = 0U;
    uint32_t errors = 0U;
    uint8_t done;
    uint32_t i;

    Ex_Init();
    Ex_Print("\r\nSPI_DmaLoopback: SPI2 16-bit DMA loop-back, wire PB15 (MOSI) to PB14 (MISO)\r\n");
    for (i = 0U; i < FRAMES; i++)
    {
        g_tx[i] = (uint16_t)((i * 0x0101U) ^ 0xA55AU);
        g_rx[i] = 0U;
    }
    SpiPins();

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_SPI2));
    cfg.mode = SPI_MODE_MASTER;
    cfg.data_bits = 16U;
    cfg.cpol = 0U;
    cfg.cpha = 0U;
    cfg.lsb_first = 0U;
    cfg.prescaler = 2U; /* PCLK1 / (2 << 2) = 16 MHz / 8 = 2 MHz */
    cfg.nss = SPI_NSS_SOFT;
    cfg.nss_pulse = 0U;
    cfg.frame_format = SPI_FRAME_MOTOROLA;
    cfg.direction = SPI_DIR_FULL_DUPLEX;
    cfg.crc_enable = 0U;
    EX_CHECK(SPI_Init(SPI2, &cfg)); /* clears the DMA enables: set them after each init */

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DMA1));
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DMAMUX1)); /* separate enable on G4 */
    DmaChannel(RX_CH, REQ_SPI2_RX, g_rx, 0U, 2U);
    DmaChannel(TX_CH, REQ_SPI2_TX, g_tx, 1U, 1U);

    /* Start order (RM0440 42.5.9). */
    EX_CHECK(SPI_DmaConfig(SPI2, SPI_DMA_RX, 1U));
    EX_CHECK(DMA_Enable(RX_CH, 1U));
    EX_CHECK(DMA_Enable(TX_CH, 1U));
    EX_CHECK(SPI_DmaConfig(SPI2, SPI_DMA_TX, 1U));
    EX_CHECK(SPI_Enable(SPI2, 1U)); /* the transfer starts here */

    done = WaitBoth(10U); /* 2.05 ms of clock time; bound 10 ms */

    /* Stop order: DMA channels off, SPI off (BUSY until the last frame), DMA enables off. */
    EX_CHECK(DMA_Enable(TX_CH, 0U));
    EX_CHECK(DMA_Enable(RX_CH, 0U));
    EX_WAIT(SPI_Enable(SPI2, 0U), 5U);
    EX_CHECK(SPI_DmaConfig(SPI2, (uint32_t)(SPI_DMA_RX | SPI_DMA_TX), 0U));
    EX_CHECK(SPI_GetErrors(SPI2, &spi_errors));
    EX_WAIT(DMA_DeInit(TX_CH), 1U);
    EX_WAIT(DMA_DeInit(RX_CH), 1U);

    for (i = 0U; i < FRAMES; i++)
    {
        if (g_rx[i] != g_tx[i])
        {
            if (errors < 4U)
            {
                Ex_Print("  frame ");
                Ex_PrintU32(i);
                Ex_Print(" sent ");
                Ex_PrintHex(g_tx[i]);
                Ex_Print(" got ");
                Ex_PrintHex(g_rx[i]);
                Ex_Print("\r\n");
            }
            errors++;
        }
    }
    if (spi_errors != 0U)
    {
        Ex_Print("SPI error flags "); /* OVR / MODF / CRCERR / FRE */
        Ex_PrintHex(spi_errors);
        Ex_Print("\r\n");
        errors++;
    }
    if (done == 0U)
    {
        errors++;
    }
    if (errors == 0U)
    {
        Ex_Print("DMA loop-back OK, 256 frames of 16 bit\r\n");
    }
    else
    {
        Ex_Print("DMA loop-back FAILED, errors: ");
        Ex_PrintU32(errors);
        Ex_Print(" (check the jumper)\r\n");
    }

    for (;;)
    {
        Ex_LedToggle(); /* slow blink = OK, fast blink = failed */
        Ex_DelayMs((errors == 0U) ? 1000U : 100U);
    }
}
