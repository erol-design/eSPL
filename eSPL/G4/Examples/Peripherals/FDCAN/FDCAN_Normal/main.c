/* SPDX-License-Identifier: MIT */
/* FDCAN_Normal: FDCAN1 on a real CAN bus, 500 kbit/s classic frames, through a transceiver.
 * Every 100 ms the board sends ID 0x321 (8 bytes, a 32-bit counter in bytes 0..3, little endian).
 * Every standard frame received from the bus is taken from RX FIFO 0 in the interrupt and printed
 * by the main loop. Once a second the error counters (TEC / REC), the error state and the last
 * error code are printed, and immediately when the core reports warning / passive / bus-off. On
 * bus-off the board stops sending and prints BUS-OFF; pressing B1 starts the bus-off recovery
 * (FDCAN_LeaveInit, then the core waits for 129 x 11 recessive bits) - the recovery is a visible
 * operator action, never automatic.
 *
 * Pins: FDCAN1_RX PA11 / FDCAN1_TX PA12, AF9 (morpho CN10). PB8 / PB9 (AF9) would also work on
 * G431, but PB8 is BOOT0 on G4: a transceiver pulling RXD low at reset could change the boot
 * mode.
 * Clock: the FDCAN kernel clock is the HSE 24 MHz crystal. CAN needs an accurate bit clock: the
 * nodes of a bus must agree within a few tenths of a percent (500 kbit/s, 16 tq, SJW 2: below
 * 0.5 % per node), HSI16 is specified to +-1 % only over temperature.
 *   24 MHz / 3 = 8 MHz tq, 1 + 13 + 2 = 16 tq -> 500 kbit/s, sample point 87.5 % (CiA 301).
 *
 * Shows: caller duties of the FDCAN driver for a real bus: HSE kernel clock, pins configured
 * after the clock (FDCAN leaves reset in INIT with TX recessive), NVIC; stale IR bits cleared
 * (FDCAN_ClearIrq) before the line is enabled and the NVIC pending bit cleared before
 * NVIC_Enable (KSM-12); interrupt groups routed to line 0 (ILS = 0) whose handler services every
 * enabled flag (CCL-2 CAN-11a); RF0N cleared before the drain and the FIFO read until
 * WOULD_BLOCK (CCL-2 CAN-06a: a frame arriving during the drain raises a new interrupt);
 * message lost (RF0L) captured before it is cleared; the main loop serialized against the ISR
 * (the FDCAN line is masked in the NVIC around every main-loop call on FDCAN1); the destructive
 * FDCAN_Status read (LEC reset to 7, CEL cleared: one snapshot is kept and printed); error
 * passive detected through EPE (CCL-2 CAN-10b); WOULD_BLOCK when the 3-element TX FIFO is full
 * (no ACK, no other node); STATE from TryWrite after bus-off (INIT = 1 set by hardware).
 * The IR register is read with FDCAN_FastReadIrq (stm32g4_fast.h): the checked API has no IR
 * read. ES0431 2.1.3: every handler ends with a DSB (the clear must reach the peripheral before
 * the exception return, else the IRQ can be taken twice). B1 (PC13) is used as a button: no LSE
 * runs in this example, so the PC13 / LSE erratum does not apply. */
#include "ex_board.h"

#define CAN_TX_ID 0x321UL
#define CAN_IRQ FDCAN1_IT0_IRQn
#define CAN_STATE_EVENTS (FDCAN_IR_BO | FDCAN_IR_EP | FDCAN_IR_EW)
#define CAN_IRQ_EVENTS (FDCAN_IR_RF0N | FDCAN_IR_RF0L | CAN_STATE_EVENTS)
#define RX_RING 8U /* power of two */
#define INIT_TIMEOUT_MS 10U

/* Written by the ISR, read by the main loop (single producer, single consumer). */
static FDCAN_FrameTypeDef g_rx_ring[RX_RING];
static volatile uint32_t g_rx_head;
static volatile uint32_t g_rx_tail;
static volatile uint32_t g_rx_dropped; /* ring full: frame read from the FIFO but not kept */
static volatile uint32_t g_rx_lost;    /* RF0L: the hardware FIFO overflowed */
static volatile uint32_t g_state_events;

void FDCAN1_IT0_IRQHandler(void);

void FDCAN1_IT0_IRQHandler(void)
{
    uint32_t ir = FDCAN_FastReadIrq(FDCAN1) & CAN_IRQ_EVENTS;
    SPL_Status st = SPL_OK;

    if ((ir & FDCAN_IR_RF0N) != 0U)
    {
        /* Clear first, then drain: a frame that arrives during the drain sets RF0N again. */
        EX_CHECK(FDCAN_ClearIrq(FDCAN1, FDCAN_IR_RF0N));
        while (st == SPL_OK)
        {
            uint32_t head = g_rx_head;

            if ((head - g_rx_tail) < RX_RING)
            {
                st = FDCAN_TryRead(FDCAN1, 0U, &g_rx_ring[head & (RX_RING - 1U)]);
                if (st == SPL_OK)
                {
                    g_rx_head = head + 1U;
                }
            }
            else
            {
                FDCAN_FrameTypeDef discard;

                st = FDCAN_TryRead(FDCAN1, 0U, &discard);
                if (st == SPL_OK)
                {
                    g_rx_dropped++; /* counted and printed, never hidden */
                }
            }
        }
        /* WOULD_BLOCK: FIFO empty. STATE: INIT = 1 (bus-off) and the FIFO empty. Any other
         * status is a driver or hardware error and stops the example. */
        if ((st != SPL_WOULD_BLOCK) && (st != SPL_ERR_STATE))
        {
            Ex_Fatal(st, (uint32_t)__LINE__);
        }
    }
    if ((ir & FDCAN_IR_RF0L) != 0U)
    {
        g_rx_lost++; /* captured before the clear (driver rule) */
        EX_CHECK(FDCAN_ClearRxLost(FDCAN1, 0U));
    }
    if ((ir & CAN_STATE_EVENTS) != 0U)
    {
        g_state_events |= ir & CAN_STATE_EVENTS;
        EX_CHECK(FDCAN_ClearIrq(FDCAN1, ir & CAN_STATE_EVENTS));
    }
    __DSB(); /* ES0431 2.1.3 */
}

static void WaitInit(uint8_t want)
{
    uint8_t ready = (uint8_t)(want ^ 1U);
    uint32_t t0 = Ex_Millis();

    EX_CHECK(FDCAN_InitReady(FDCAN1, &ready));
    while (ready != want)
    {
        if (Ex_Expired(t0, INIT_TIMEOUT_MS) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
        EX_CHECK(FDCAN_InitReady(FDCAN1, &ready));
    }
}

static void HseStart(void)
{
    uint8_t ready = 0U;
    uint32_t t0;

    EX_WAIT(RCC_SetHseBypass(0U), 10U); /* crystal X3, not the ST-LINK MCO */
    EX_CHECK(RCC_StartOsc(RCC_OSC_HSE));
    t0 = Ex_Millis();
    EX_CHECK(RCC_GetOscReady(RCC_OSC_HSE, &ready));
    while (ready == 0U)
    {
        if (Ex_Expired(t0, 200U) != 0U)
        {
            Ex_Print("HSE not ready: crystal X3 missing or not connected (see README)\r\n");
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
        EX_CHECK(RCC_GetOscReady(RCC_OSC_HSE, &ready));
    }
}

static void CanPins(void)
{
    GPIO_InitTypeDef pin;

    EX_CHECK(RCC_GpioClockEnable(GPIOA));
    GPIO_StructInit(&pin);
    pin.pins = (1UL << 11U) | (1UL << 12U); /* PA11 FDCAN1_RX, PA12 FDCAN1_TX */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_HIGH;
    pin.pull = (uint32_t)GPIO_PULL_UP; /* RX idles recessive also without the transceiver */
    pin.alternate = 9U;                /* AF9 = FDCAN1 */
    pin.initial_level = 0U;
    EX_CHECK(GPIO_Init(GPIOA, &pin));
}

static void CanSetup(void)
{
    FDCAN_NominalTimingTypeDef nt;
    FDCAN_ConfigTypeDef cfg;
    FDCAN_FilterTypeDef flt;
    uint32_t hz = 0U;

    HseStart();
    EX_CHECK(RCC_SetKernelClock(RCC_KERNEL_FDCAN, RCC_KCLK_HSE));
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_FDCAN));
    /* Pins after the clock: the clocked core holds TX recessive (INIT = 1 after reset), so no
     * undefined level reaches a live bus. */
    CanPins();
    /* Direct register read, no driver API: shared kernel clock divider, reset value /1. */
    if ((FDCAN_CONFIG->CKDIV & FDCAN_CKDIV_PDIV_Msk) != 0U)
    {
        Ex_Fatal(SPL_ERR_STATE, (uint32_t)__LINE__);
    }
    EX_CHECK(RCC_GetKernelClock(RCC_KERNEL_FDCAN, EX_HSE_HZ, &hz));
    if (hz != EX_HSE_HZ)
    {
        Ex_Fatal(SPL_ERR_STATE, (uint32_t)__LINE__);
    }

    EX_WAIT(FDCAN_RequestInit(FDCAN1), 10U);
    WaitInit(1U);

    nt.prescaler = 3U; /* 24 MHz / 3 = 8 MHz tq */
    nt.seg1 = 13U;
    nt.seg2 = 2U; /* 16 tq -> 500 kbit/s, sample point 87.5 % */
    nt.sjw = 2U;
    EX_CHECK(FDCAN_SetNominalTiming(FDCAN1, &nt));

    cfg.std_filter_count = 1U;
    cfg.ext_filter_count = 0U;
    cfg.nonmatch_std = FDCAN_NONMATCH_REJECT;
    cfg.nonmatch_ext = FDCAN_NONMATCH_REJECT; /* extended frames are not used here */
    cfg.reject_remote_std = 1U;
    cfg.reject_remote_ext = 1U;
    cfg.tx_queue = 0U;
    cfg.fd_enable = 0U;
    cfg.brs_enable = 0U;
    EX_CHECK(FDCAN_Configure(FDCAN1, &cfg));

    /* Bus monitor style: every standard ID is accepted on purpose (range 0..0x7FF). A product
     * accepts only the IDs it handles. */
    flt.type = FDCAN_FILTER_RANGE;
    flt.action = FDCAN_FILTER_TO_FIFO0;
    flt.id1 = 0x000U;
    flt.id2 = 0x7FFU;
    EX_CHECK(FDCAN_SetStdFilter(FDCAN1, 0U, &flt));

    /* FDCAN_MODE_NORMAL is the reset state; written anyway so that the mode is explicit. */
    EX_CHECK(FDCAN_SetTestMode(FDCAN1, FDCAN_MODE_NORMAL));
    EX_CHECK(FDCAN_LeaveInit(FDCAN1));
    WaitInit(0U);

    /* Interrupts: stale IR bits first, then IE; all groups on line 0 (ILS = 0) -> IT0. */
    EX_CHECK(FDCAN_ClearIrq(FDCAN1, CAN_IRQ_EVENTS));
    EX_CHECK(FDCAN_IrqEnable(FDCAN1, FDCAN_IE_RF0NE | FDCAN_IE_RF0LE | FDCAN_IE_BOE | FDCAN_IE_EPE |
                                         FDCAN_IE_EWE));
    EX_CHECK(FDCAN_IrqLineSelect(FDCAN1, 0U));
    EX_CHECK(FDCAN_IrqLineEnable(FDCAN1, FDCAN_ILE_EINT0));
    EX_CHECK(NVIC_SetIrqPriority(CAN_IRQ, 1U, 0U));
    EX_CHECK(NVIC_ClearPending(CAN_IRQ)); /* NVIC_Enable caller duty */
    EX_CHECK(NVIC_Enable(CAN_IRQ));
}

static void PrintByte(uint8_t b)
{
    static const char hex[] = "0123456789ABCDEF";
    char s[4];

    s[0] = ' ';
    s[1] = hex[(b >> 4U) & 0xFU];
    s[2] = hex[b & 0xFU];
    s[3] = '\0';
    Ex_Print(s);
}

static void PrintRx(void)
{
    while (g_rx_tail != g_rx_head)
    {
        const FDCAN_FrameTypeDef *f = &g_rx_ring[g_rx_tail & (RX_RING - 1U)];
        uint32_t i;

        Ex_Print("RX ");
        Ex_PrintHex(f->id);
        Ex_Print(" [");
        Ex_PrintU32(f->length);
        Ex_Print("]");
        for (i = 0U; i < f->length; i++)
        {
            PrintByte(f->data[i]);
        }
        Ex_Print("\r\n");
        g_rx_tail = g_rx_tail + 1U; /* slot handed back to the ISR after the copy-out */
    }
}

/* One FDCAN_Status snapshot (destructive read), taken with the FDCAN line masked. */
static void ReadStatus(uint32_t *psr, uint32_t *ecr)
{
    EX_CHECK(NVIC_Disable(CAN_IRQ));
    EX_CHECK(FDCAN_Status(FDCAN1, psr, ecr));
    EX_CHECK(NVIC_Enable(CAN_IRQ));
}

static void PrintStatus(uint32_t psr, uint32_t ecr, uint32_t tx_ok, uint32_t tx_full)
{
    Ex_Print("TEC ");
    Ex_PrintU32((ecr & FDCAN_ECR_TEC_Msk) >> FDCAN_ECR_TEC_Pos);
    Ex_Print(" REC ");
    Ex_PrintU32((ecr & FDCAN_ECR_REC_Msk) >> FDCAN_ECR_REC_Pos);
    Ex_Print(((psr & FDCAN_PSR_BO_Msk) != 0U)   ? " BUS-OFF"
             : ((psr & FDCAN_PSR_EP_Msk) != 0U) ? " passive"
             : ((psr & FDCAN_PSR_EW_Msk) != 0U) ? " warning"
                                                : " active");
    Ex_Print(" LEC ");
    Ex_PrintU32(psr & FDCAN_PSR_LEC_Msk); /* 0 none, 3 ACK error, 7 no change since last read */
    Ex_Print(" tx ");
    Ex_PrintU32(tx_ok);
    Ex_Print(" txfull ");
    Ex_PrintU32(tx_full);
    Ex_Print(" rxlost ");
    Ex_PrintU32(g_rx_lost);
    Ex_Print(" rxdrop ");
    Ex_PrintU32(g_rx_dropped);
    Ex_Print("\r\n");
}

int main(void)
{
    FDCAN_FrameTypeDef tx = {0};
    uint32_t counter = 0U;
    uint32_t tx_ok = 0U;
    uint32_t tx_full = 0U;
    uint32_t t_tx;
    uint32_t t_status;
    uint32_t psr = 0U;
    uint32_t ecr = 0U;
    uint8_t bus_off = 0U;
    SPL_Status st;

    Ex_Init();
    Ex_Print("\r\nFDCAN_Normal: FDCAN1 PA11/PA12, 500 kbit/s, kernel clock HSE\r\n");
    CanSetup();
    t_tx = Ex_Millis();
    t_status = t_tx;

    tx.id = CAN_TX_ID;
    tx.length = 8U;
    for (;;)
    {
        PrintRx();

        if (g_state_events != 0U)
        {
            EX_CHECK(NVIC_Disable(CAN_IRQ));
            g_state_events = 0U;
            EX_CHECK(NVIC_Enable(CAN_IRQ));
            ReadStatus(&psr, &ecr);
            PrintStatus(psr, ecr, tx_ok, tx_full);
            if (((psr & FDCAN_PSR_BO_Msk) != 0U) && (bus_off == 0U))
            {
                bus_off = 1U;
                Ex_Print("BUS-OFF: transmission stopped, press B1 to start the recovery\r\n");
            }
        }

        if ((bus_off == 0U) && (Ex_Expired(t_tx, 100U) != 0U))
        {
            t_tx += 100U;
            tx.data[0] = (uint8_t)counter;
            tx.data[1] = (uint8_t)(counter >> 8U);
            tx.data[2] = (uint8_t)(counter >> 16U);
            tx.data[3] = (uint8_t)(counter >> 24U);
            EX_CHECK(NVIC_Disable(CAN_IRQ));
            st = FDCAN_TryWrite(FDCAN1, &tx, (uint32_t *)0);
            EX_CHECK(NVIC_Enable(CAN_IRQ));
            if (st == SPL_OK)
            {
                tx_ok++;
                counter++;
            }
            else if (st == SPL_WOULD_BLOCK)
            {
                tx_full++; /* 3 frames pending: no ACK from another node, or the bus is busy */
            }
            else if (st == SPL_ERR_STATE)
            {
                bus_off = 1U; /* INIT = 1 set by hardware */
                Ex_Print("TX refused (INIT = 1): bus-off, press B1 to start the recovery\r\n");
            }
            else
            {
                Ex_Fatal(st, (uint32_t)__LINE__);
            }
        }

        if ((bus_off != 0U) && (Ex_ButtonPressed() != 0U))
        {
            uint32_t t_release = Ex_Millis();

            Ex_Print("bus-off recovery started\r\n");
            EX_CHECK(NVIC_Disable(CAN_IRQ));
            EX_CHECK(FDCAN_LeaveInit(FDCAN1)); /* then 129 x 11 recessive bits on the bus */
            WaitInit(0U);
            EX_CHECK(NVIC_Enable(CAN_IRQ));
            bus_off = 0U;
            t_tx = Ex_Millis();
            while (Ex_ButtonPressed() != 0U) /* one recovery per press, bounded */
            {
                if (Ex_Expired(t_release, 10000U) != 0U)
                {
                    break;
                }
            }
        }

        if (Ex_Expired(t_status, 1000U) != 0U)
        {
            t_status += 1000U;
            ReadStatus(&psr, &ecr);
            PrintStatus(psr, ecr, tx_ok, tx_full);
            Ex_LedToggle(); /* 1 Hz blink: the main loop runs */
        }
    }
}
