/* SPDX-License-Identifier: MIT */
/* USART_DmaTxRx: USART1 sends a 200-byte block to itself, transmit and receive both by DMA,
 * while the CPU only counts idle loops. One jumper: PC4 (Arduino D1, USART1_TX) to PC5 (Arduino
 * D0, USART1_RX). USART1: 115200 8N1, kernel clock PCLK2 = 16 MHz (reset selection).
 *   DMA1 channel 1  peripheral -> memory  USART1_RDR  DMAMUX request 24 (USART1_RX)
 *   DMA1 channel 2  memory -> peripheral  USART1_TDR  DMAMUX request 25 (USART1_TX)
 * (RM0440 Table 93.) 200 frames x 10 bit at 115200 bit/s = 17.4 ms of line time.
 * Without the jumper nothing arrives: the receive channel times out and the result is FAILED.
 * Shows: the DMAMUX request routing done by the application, the G4 clock duty "DMA1 and
 * DMAMUX1 are two RCC enables", the start order (receive channel armed before the transmitter;
 * DMAT set only after the transmit channel is enabled, because TXE requests at once), DDRE (the
 * USART stops the receive DMA on a reception error, so a framing error is never silently copied
 * into the buffer), completion seen in the DMA channel interrupts (each channel has its own
 * vector on G4; the handler clears TC / HT / TE but never GIF while the channel runs, ES0431
 * 2.3.1), USART_TxComplete for the last stop bit, and the stop order (DMA channels off before
 * the USART requests and before any USART_Disable). */
#include "ex_board.h"

#define BLOCK 200U
#define BAUD 115200UL
#define REQ_USART1_RX 24U /* RM0440 Table 93 */
#define REQ_USART1_TX 25U
/* Channel flag nibble of DMA_Flags / DMA_ClearFlags (only GIF has a name in stm32g4_dma.h). */
#define DMA_TCIF 0x2U
#define DMA_HTIF 0x4U
#define DMA_TEIF 0x8U
#define DMA_EVENT_FLAGS (DMA_TCIF | DMA_HTIF | DMA_TEIF) /* clearable while the channel runs */
#define DMA_IT_TC_TE 0x5U                                /* DMA_Interrupts mask: bit0 TC, bit2 TE */
#define DMA_IRQ_PRIORITY 1U

#define RX_CH DMA1_Channel1
#define TX_CH DMA1_Channel2

static uint8_t g_tx[BLOCK];
static uint8_t g_rx[BLOCK];
static volatile uint8_t g_rx_done;
static volatile uint8_t g_tx_done;
static volatile uint8_t g_dma_error;

void DMA1_Channel1_IRQHandler(void);
void DMA1_Channel2_IRQHandler(void);

/* The handler clears the flags it served (the hardware does not). HT is set too (its interrupt
 * is off) and is cleared with the others so that a later DMA_Enable(ch, 1) does not see a stale
 * flag. */
static void ServeChannel(DMA_Channel_TypeDef *ch, volatile uint8_t *done)
{
    uint8_t flags = 0U;

    EX_CHECK(DMA_Flags(ch, &flags));
    if ((flags & DMA_TEIF) != 0U)
    {
        g_dma_error = 1U; /* bus error: the hardware has disabled the channel */
    }
    if ((flags & DMA_TCIF) != 0U)
    {
        *done = 1U;
    }
    if ((flags & DMA_EVENT_FLAGS) != 0U)
    {
        EX_CHECK(DMA_ClearFlags(ch, (uint8_t)(flags & DMA_EVENT_FLAGS)));
    }
}

void DMA1_Channel1_IRQHandler(void)
{
    ServeChannel(RX_CH, &g_rx_done);
}

void DMA1_Channel2_IRQHandler(void)
{
    ServeChannel(TX_CH, &g_tx_done);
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
    pin.pull = (uint32_t)GPIO_PULL_UP; /* RX idles high without the wire: no false start bits */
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
    EX_CHECK(RCC_GetUsartKernelClock(USART1, EX_HSE_HZ, &cfg.kernel_hz));
    cfg.baudrate = BAUD;
    cfg.word_length = USART_WORDLENGTH_8B;
    cfg.parity = USART_PARITY_NONE;
    cfg.stop_bits = USART_STOPBITS_1;
    cfg.oversampling = USART_OVERSAMPLING_16;
    cfg.prescaler = USART_PRESC_DIV1;
    cfg.direction = (uint8_t)(USART_DIR_TX | USART_DIR_RX);
    cfg.flow_control = USART_FLOW_NONE;
    cfg.options = 0U;
    EX_CHECK(USART_InitEx(USART1, &cfg));
    EX_CHECK(USART_DmaConfig(USART1, USART_DMA_DDRE)); /* DDRE is a UE = 0 field */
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

    EX_CHECK(USART_ErrorFlags(USART1, &errors)); /* e.g. a frame seen while the pins switched */
    if (errors != 0U)
    {
        EX_CHECK(USART_ClearErrorFlags(USART1, errors));
    }
}

static void DmaChannel(DMA_Channel_TypeDef *ch, uint8_t request, uint32_t peripheral,
                       uint8_t *buffer, uint32_t direction)
{
    DMA_InitTypeDef cfg;

    cfg.peripheral_address = peripheral;
    cfg.memory_address = (uint32_t)buffer;
    cfg.direction = direction;
    cfg.count = (uint16_t)BLOCK;
    cfg.peripheral_width = 0U; /* 8 bit: RDR / TDR hold one 8-bit frame */
    cfg.memory_width = 0U;
    cfg.peripheral_increment = 0U;
    cfg.memory_increment = 1U;
    cfg.circular = 0U;
    cfg.priority = (direction == 0U) ? 2U : 1U; /* reception must not wait behind transmission */
    EX_CHECK(DMA_Init(ch, &cfg));
    EX_CHECK(DMAMUX_SetRequest(ch, request)); /* channel still disabled: allowed */
    EX_CHECK(DMA_ClearFlags(ch, 0xFU));       /* channel off: GIF may be cleared too */
    EX_CHECK(DMA_Interrupts(ch, DMA_IT_TC_TE));
}

int main(void)
{
    uint32_t idle_loops = 0U;
    uint32_t errors = 0U;
    uint32_t usart_errors = 0U;
    uint16_t remaining = 0U;
    uint8_t complete = 0U;
    uint32_t elapsed;
    uint32_t t0;
    uint32_t i;

    Ex_Init();
    Ex_Print("\r\nUSART_DmaTxRx: USART1 TX and RX by DMA, wire PC4 (D1) to PC5 (D0)\r\n");
    for (i = 0U; i < BLOCK; i++)
    {
        g_tx[i] = (uint8_t)((i * 7U) + 3U);
        g_rx[i] = 0U;
    }

    UsartPins();
    UsartInit();
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DMA1));
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DMAMUX1)); /* separate enable on G4 */
    DmaChannel(RX_CH, REQ_USART1_RX, (uint32_t)&USART1->RDR, g_rx, 0U);
    DmaChannel(TX_CH, REQ_USART1_TX, (uint32_t)&USART1->TDR, g_tx, 1U);

    EX_CHECK(NVIC_SetGrouping(NVIC_PRIOGROUP_4));
    EX_CHECK(NVIC_SetIrqPriority(DMA1_Channel1_IRQn, DMA_IRQ_PRIORITY, 0U));
    EX_CHECK(NVIC_SetIrqPriority(DMA1_Channel2_IRQn, DMA_IRQ_PRIORITY, 0U));
    EX_CHECK(NVIC_ClearPending(DMA1_Channel1_IRQn));
    EX_CHECK(NVIC_ClearPending(DMA1_Channel2_IRQn));
    EX_CHECK(NVIC_Enable(DMA1_Channel1_IRQn));
    EX_CHECK(NVIC_Enable(DMA1_Channel2_IRQn));

    /* Start order: receiver armed first, then the transmit channel, then its request. */
    EX_CHECK(DMA_Enable(RX_CH, 1U));
    EX_CHECK(USART_DmaConfig(USART1, (uint32_t)(USART_DMA_RX | USART_DMA_DDRE)));
    EX_CHECK(DMA_Enable(TX_CH, 1U));
    EX_CHECK(USART_DmaConfig(USART1, (uint32_t)(USART_DMA_RX | USART_DMA_TX | USART_DMA_DDRE)));

    /* 17.4 ms of line time; the CPU is free meanwhile. Bound 50 ms. */
    t0 = Ex_Millis();
    while (((g_rx_done == 0U) || (g_tx_done == 0U)) && (g_dma_error == 0U) &&
           (Ex_Expired(t0, 50U) == 0U))
    {
        idle_loops++;
    }
    elapsed = Ex_Millis() - t0;
    /* The transmit channel ends when the last byte is in TDR; TC marks its last stop bit. */
    if (g_tx_done != 0U)
    {
        EX_WAIT_FLAG(USART_TxComplete(USART1, &complete), complete, 5U);
        EX_CHECK(USART_ClearTxComplete(USART1));
    }

    /* Stop order: DMA channels off, then the USART requests (and only then a USART_Disable). */
    EX_CHECK(DMA_Enable(TX_CH, 0U));
    EX_CHECK(DMA_Enable(RX_CH, 0U));
    EX_CHECK(DMA_Remaining(RX_CH, &remaining));
    EX_CHECK(USART_DmaConfig(USART1, USART_DMA_DDRE));
    EX_CHECK(USART_ErrorFlags(USART1, &usart_errors));
    if (usart_errors != 0U)
    {
        EX_CHECK(USART_ClearErrorFlags(USART1, usart_errors));
    }
    EX_CHECK(NVIC_Disable(DMA1_Channel1_IRQn));
    EX_CHECK(NVIC_Disable(DMA1_Channel2_IRQn));
    EX_WAIT(DMA_DeInit(TX_CH), 1U);
    EX_WAIT(DMA_DeInit(RX_CH), 1U);

    for (i = 0U; i < BLOCK; i++)
    {
        if (g_rx[i] != g_tx[i])
        {
            errors++;
        }
    }
    Ex_Print("received ");
    Ex_PrintU32(BLOCK - (uint32_t)remaining);
    Ex_Print(" of ");
    Ex_PrintU32(BLOCK);
    Ex_Print(" bytes in ");
    Ex_PrintU32(elapsed);
    Ex_Print(" ms, CPU idle loops meanwhile: ");
    Ex_PrintU32(idle_loops);
    Ex_Print("\r\n");
    if ((g_dma_error != 0U) || (usart_errors != 0U))
    {
        Ex_Print("DMA transfer error ");
        Ex_PrintU32(g_dma_error);
        Ex_Print(", USART error flags ");
        Ex_PrintHex(usart_errors); /* bit0 PE, bit1 FE, bit2 NE, bit3 ORE; DDRE stopped the DMA */
        Ex_Print("\r\n");
        errors++;
    }
    Ex_Print((errors == 0U) ? "DMA loop-back OK\r\n" : "DMA loop-back FAILED (check the wire)\r\n");

    for (;;)
    {
        Ex_LedToggle(); /* slow blink = OK, fast blink = failed */
        Ex_DelayMs((errors == 0U) ? 1000U : 100U);
    }
}
