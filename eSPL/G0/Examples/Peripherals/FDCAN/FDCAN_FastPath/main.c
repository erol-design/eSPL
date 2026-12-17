/* SPDX-License-Identifier: MIT */
/* FDCAN_FastPath: the classic CAN hot path (Docs/FAST_PATH.md section 8) in FDCAN1 internal
 * loop-back at 500 kbit/s. The main loop sends 200 classic frames (ID 0x0F0, a 32-bit sequence
 * number in bytes 0..3) with FDCAN_TryWriteClassic; the RX FIFO 0 interrupt reads them with
 * FDCAN_TryReadClassic and checks the sequence. Then one CAN FD frame is sent with the interrupt
 * masked: FDCAN_TryReadClassic refuses it with SPL_ERR_UNSUPPORTED and leaves it in the FIFO
 * (never truncated to 8 bytes), and FDCAN_TryRead reads it.
 *
 * Shows: FDCAN_ClassicFrameTypeDef (8 bytes, one copy instead of the 64-byte FD frame and a
 * double copy) with the same state and value checks as TryRead / TryWrite; the hot-path accessors
 * of stm32g0_fast.h in the ISR (FDCAN_FastReadIrq, FDCAN_FastClearIrq: unchecked single register
 * accesses, caller duties Y1 / Y2: FDCAN1 is configured and named as a CMSIS constant); RF0N
 * cleared before the drain; the main loop serialized against the ISR with a short PRIMASK
 * critical section (the driver allows no concurrent call on one instance). Bring-up, clock and
 * CKDIV as in FDCAN_Loopback. */
#include "ex_board.h"

#if SPL_G0_HAS_FDCAN

#define CAN_KERNEL_HZ 16000000UL
#define FRAMES 200U
#define CAN_ID 0x0F0UL
#define CAN_IRQ TIM16_FDCAN_IT0_IRQn

static volatile uint32_t g_rx_count;
static volatile uint32_t g_seq_errors;
static volatile SPL_Status g_isr_status = SPL_OK;

void TIM16_FDCAN_IT0_IRQHandler(void);

void TIM16_FDCAN_IT0_IRQHandler(void)
{
    FDCAN_ClassicFrameTypeDef f;
    SPL_Status st = SPL_OK;

    if ((FDCAN_FastReadIrq(FDCAN1) & FDCAN_IR_RF0N) != 0U)
    {
        FDCAN_FastClearIrq(FDCAN1, FDCAN_IR_RF0N); /* clear first, then drain */
        while (st == SPL_OK)
        {
            st = FDCAN_TryReadClassic(FDCAN1, 0U, &f);
            if (st == SPL_OK)
            {
                uint32_t seq = (uint32_t)f.data[0] | ((uint32_t)f.data[1] << 8U) |
                               ((uint32_t)f.data[2] << 16U) | ((uint32_t)f.data[3] << 24U);

                if ((f.id != CAN_ID) || (f.length != 8U) || (seq != g_rx_count))
                {
                    g_seq_errors++;
                }
                g_rx_count++;
            }
        }
        if (st != SPL_WOULD_BLOCK)
        {
            g_isr_status = st; /* reported by the main loop */
        }
    }
}

static void WaitInit(uint8_t want)
{
    uint8_t ready = (uint8_t)(want ^ 1U);
    uint32_t t0 = Ex_Millis();

    EX_CHECK(FDCAN_InitReady(FDCAN1, &ready));
    while (ready != want)
    {
        if (Ex_Expired(t0, 10U) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
        EX_CHECK(FDCAN_InitReady(FDCAN1, &ready));
    }
}

static void CanSetup(void)
{
    FDCAN_NominalTimingTypeDef nt;
    FDCAN_ConfigTypeDef cfg;
    FDCAN_FilterTypeDef flt;
    uint32_t hz = 0U;

    EX_CHECK(RCC_SetKernelClock(RCC_KERNEL_FDCAN, RCC_KSRC_PCLK));
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_FDCAN));
    if ((FDCAN_CONFIG->CKDIV & FDCAN_CKDIV_PDIV_Msk) != 0U) /* reset value /1, no SPL API */
    {
        Ex_Fatal(SPL_ERR_STATE, (uint32_t)__LINE__);
    }
    EX_CHECK(RCC_GetKernelClock(RCC_KERNEL_FDCAN, 0U, &hz));
    if (hz != CAN_KERNEL_HZ)
    {
        Ex_Fatal(SPL_ERR_STATE, (uint32_t)__LINE__);
    }

    EX_WAIT(FDCAN_RequestInit(FDCAN1), 10U);
    WaitInit(1U);
    nt.prescaler = 2U; /* 16 MHz / 2, 16 tq -> 500 kbit/s */
    nt.seg1 = 13U;
    nt.seg2 = 2U;
    nt.sjw = 2U;
    EX_CHECK(FDCAN_SetNominalTiming(FDCAN1, &nt));
    cfg.std_filter_count = 1U;
    cfg.ext_filter_count = 0U;
    cfg.nonmatch_std = FDCAN_NONMATCH_REJECT;
    cfg.nonmatch_ext = FDCAN_NONMATCH_REJECT;
    cfg.reject_remote_std = 1U;
    cfg.reject_remote_ext = 1U;
    cfg.tx_queue = 0U;
    cfg.fd_enable = 1U; /* only for the FD frame at the end; no BRS, no data timing needed */
    cfg.brs_enable = 0U;
    EX_CHECK(FDCAN_Configure(FDCAN1, &cfg));
    flt.type = FDCAN_FILTER_RANGE;
    flt.action = FDCAN_FILTER_TO_FIFO0;
    flt.id1 = 0x0F0U;
    flt.id2 = 0x0FFU;
    EX_CHECK(FDCAN_SetStdFilter(FDCAN1, 0U, &flt));
    EX_CHECK(FDCAN_SetTestMode(FDCAN1, FDCAN_MODE_INT_LOOPBACK));
    EX_CHECK(FDCAN_LeaveInit(FDCAN1));
    WaitInit(0U);

    EX_CHECK(FDCAN_ClearIrq(FDCAN1, FDCAN_IR_RF0N));
    EX_CHECK(FDCAN_IrqEnable(FDCAN1, FDCAN_IE_RF0NE));
    EX_CHECK(FDCAN_IrqLineSelect(FDCAN1, 0U)); /* RX FIFO 0 group on line 0 -> FDCAN_IT0 */
    EX_CHECK(FDCAN_IrqLineEnable(FDCAN1, FDCAN_ILE_EINT0));
    EX_CHECK(NVIC_SetIrqPriority(CAN_IRQ, 1U));
    EX_CHECK(NVIC_ClearPending(CAN_IRQ)); /* NVIC_Enable caller duty */
    EX_CHECK(NVIC_Enable(CAN_IRQ));
}

/* TryWriteClassic in a short critical section: the ISR uses the same instance. */
static SPL_Status SendLocked(const FDCAN_ClassicFrameTypeDef *f)
{
    uint32_t primask = __get_PRIMASK();
    SPL_Status st;

    __disable_irq();
    st = FDCAN_TryWriteClassic(FDCAN1, f, (uint32_t *)0);
    __set_PRIMASK(primask);
    return st;
}

static uint8_t FdFrameCheck(void)
{
    FDCAN_ClassicFrameTypeDef classic;
    FDCAN_FrameTypeDef fd = {0};
    FDCAN_FrameTypeDef rx = {0};
    uint32_t t0;
    SPL_Status st;
    uint32_t i;

    EX_CHECK(NVIC_Disable(CAN_IRQ)); /* poll from here on */
    fd.id = CAN_ID + 1U;
    fd.fdf = 1U;
    fd.length = 16U;
    for (i = 0U; i < 16U; i++)
    {
        fd.data[i] = (uint8_t)i;
    }
    EX_WAIT(FDCAN_TryWrite(FDCAN1, &fd, (uint32_t *)0), 10U);

    t0 = Ex_Millis();
    st = FDCAN_TryReadClassic(FDCAN1, 0U, &classic);
    while (st == SPL_WOULD_BLOCK)
    {
        if (Ex_Expired(t0, 10U) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
        st = FDCAN_TryReadClassic(FDCAN1, 0U, &classic);
    }
    Ex_Print("FD frame: TryReadClassic status ");
    Ex_PrintU32((uint32_t)st);
    Ex_Print((st == SPL_ERR_UNSUPPORTED) ? " (UNSUPPORTED, frame kept)\r\n" : " (unexpected)\r\n");
    if (st != SPL_ERR_UNSUPPORTED)
    {
        return 0U;
    }
    EX_CHECK(FDCAN_TryRead(FDCAN1, 0U, &rx)); /* the element is still there */
    Ex_Print("FD frame: TryRead len ");
    Ex_PrintU32(rx.length);
    Ex_Print("\r\n");
    return ((rx.id == fd.id) && (rx.fdf == 1U) && (rx.length == 16U) && (rx.data[15] == 15U)) ? 1U
                                                                                              : 0U;
}

int main(void)
{
    FDCAN_ClassicFrameTypeDef f = {0};
    uint32_t t0;
    uint32_t elapsed;
    uint32_t i;
    uint8_t ok;

    Ex_Init();
    Ex_Print("\r\nFDCAN_FastPath: classic CAN hot path, internal loop-back, 500 kbit/s\r\n");
    CanSetup();

    f.id = CAN_ID;
    f.length = 8U;
    t0 = Ex_Millis();
    for (i = 0U; i < FRAMES; i++)
    {
        uint32_t tw = Ex_Millis();
        SPL_Status st;

        f.data[0] = (uint8_t)i;
        f.data[1] = (uint8_t)(i >> 8U);
        f.data[2] = (uint8_t)(i >> 16U);
        f.data[3] = (uint8_t)(i >> 24U);
        st = SendLocked(&f);
        while (st == SPL_WOULD_BLOCK) /* 3-element TX FIFO full: one frame takes ~0.25 ms */
        {
            if (Ex_Expired(tw, 10U) != 0U)
            {
                Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
            }
            st = SendLocked(&f);
        }
        EX_CHECK(st);
    }
    while (g_rx_count < FRAMES)
    {
        if (Ex_Expired(t0, 1000U) != 0U)
        {
            break; /* reported below as missing frames */
        }
    }
    elapsed = Ex_Millis() - t0;
    EX_CHECK(g_isr_status);

    Ex_Print("sent ");
    Ex_PrintU32(FRAMES);
    Ex_Print(", received ");
    Ex_PrintU32(g_rx_count);
    Ex_Print(", sequence errors ");
    Ex_PrintU32(g_seq_errors);
    Ex_Print(", ");
    Ex_PrintU32(elapsed);
    Ex_Print(" ms\r\n");
    ok = ((g_rx_count == FRAMES) && (g_seq_errors == 0U)) ? 1U : 0U;
    if (FdFrameCheck() == 0U)
    {
        ok = 0U;
    }
    Ex_Print((ok != 0U) ? "fast path OK\r\n" : "FAILED\r\n");

    for (;;)
    {
        Ex_LedToggle(); /* slow blink = all OK, fast blink = a check failed */
        Ex_DelayMs((ok != 0U) ? 1000U : 100U);
    }
}

#else /* SPL_G0_HAS_FDCAN */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nFDCAN_FastPath: needs a SKU with FDCAN (STM32G0B1 / G0C1)\r\n");
    for (;;)
    {
    }
}

#endif /* SPL_G0_HAS_FDCAN */
