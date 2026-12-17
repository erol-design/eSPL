/* SPDX-License-Identifier: MIT */
/* FDCAN_FastPath: the FDCAN accessors of stm32g4_fast.h in an RX interrupt, FDCAN1 internal
 * loop-back at 500 kbit/s (kernel clock HSE 24 MHz, timing as in FDCAN_Loopback). The main loop
 * sends 200 classic frames (ID 0x0F0, a 32-bit sequence number in bytes 0..3); the RX FIFO 0
 * interrupt tests and clears RF0N with FDCAN_FastReadIrq / FDCAN_FastClearIrq and drains the FIFO
 * with the checked FDCAN_TryRead, checking the sequence. The handler run time is measured with
 * the DWT cycle counter (minimum / maximum in CPU cycles at 16 MHz). At the end the transmit
 * error counter is read with FDCAN_FastReadEcr.
 *
 * Shows: what the fast path covers on G4 - single unchecked register accesses (IR read, IR
 * write-1-to-clear with read-back, PSR / ECR read); frame transfer stays in the checked
 * FDCAN_TryRead / FDCAN_TryWrite (the G4 library has no classic-frame shortcut). Caller duties
 * Y1 / Y2 of stm32g4_fast.h: FDCAN1 is configured with the checked API first and named as the
 * CMSIS constant. RF0N is cleared before the drain (a frame arriving during the drain raises a
 * new interrupt) and the FIFO is read until WOULD_BLOCK (CCL-2 CAN-06a). The main loop is
 * serialized against the ISR with a short PRIMASK critical section around TryWrite (the driver
 * allows no concurrent call on one instance). Note: FDCAN_FastReadEcr / FDCAN_FastReadPsr are
 * plain reads of registers whose read has side effects (ECR resets CEL, PSR resets LEC), the
 * same as FDCAN_Status: keep one owner of these reads. ES0431 2.1.3: the handler ends with a
 * DSB.
 * The DWT cycle counter is a Cortex-M4 debug block (CMSIS core registers, no eSPL driver). */
#include "ex_board.h"

#define FRAMES 200U
#define CAN_ID 0x0F0UL
#define CAN_IRQ FDCAN1_IT0_IRQn
#define INIT_TIMEOUT_MS 10U

static volatile uint32_t g_rx_count;
static volatile uint32_t g_seq_errors;
static volatile uint32_t g_isr_min = 0xFFFFFFFFUL;
static volatile uint32_t g_isr_max;
static volatile SPL_Status g_isr_status = SPL_OK;

void FDCAN1_IT0_IRQHandler(void);

void FDCAN1_IT0_IRQHandler(void)
{
    uint32_t t0 = DWT->CYCCNT;
    uint32_t dt;
    FDCAN_FrameTypeDef f;
    SPL_Status st = SPL_OK;

    if ((FDCAN_FastReadIrq(FDCAN1) & FDCAN_IR_RF0N) != 0U)
    {
        FDCAN_FastClearIrq(FDCAN1, FDCAN_IR_RF0N); /* clear first, then drain */
        while (st == SPL_OK)
        {
            st = FDCAN_TryRead(FDCAN1, 0U, &f);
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
    dt = DWT->CYCCNT - t0;
    if (dt < g_isr_min)
    {
        g_isr_min = dt;
    }
    if (dt > g_isr_max)
    {
        g_isr_max = dt;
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

static void CanSetup(void)
{
    FDCAN_NominalTimingTypeDef nt;
    FDCAN_ConfigTypeDef cfg;
    FDCAN_FilterTypeDef flt;
    uint8_t ready = 0U;
    uint32_t hz = 0U;

    EX_WAIT(RCC_SetHseBypass(0U), 10U);
    EX_CHECK(RCC_StartOsc(RCC_OSC_HSE));
    EX_WAIT_FLAG(RCC_GetOscReady(RCC_OSC_HSE, &ready), ready, 200U);
    EX_CHECK(RCC_SetKernelClock(RCC_KERNEL_FDCAN, RCC_KCLK_HSE));
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_FDCAN));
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
    nt.prescaler = 3U; /* 24 MHz / 3, 16 tq -> 500 kbit/s */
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
    cfg.fd_enable = 0U;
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

    EX_CHECK(FDCAN_ClearIrq(FDCAN1, FDCAN_IR_RF0N)); /* stale flag before the line is enabled */
    EX_CHECK(FDCAN_IrqEnable(FDCAN1, FDCAN_IE_RF0NE));
    EX_CHECK(FDCAN_IrqLineSelect(FDCAN1, 0U)); /* RX FIFO 0 group on line 0 -> FDCAN1_IT0 */
    EX_CHECK(FDCAN_IrqLineEnable(FDCAN1, FDCAN_ILE_EINT0));
    EX_CHECK(NVIC_SetIrqPriority(CAN_IRQ, 1U, 0U));
    EX_CHECK(NVIC_ClearPending(CAN_IRQ)); /* NVIC_Enable caller duty */
    EX_CHECK(NVIC_Enable(CAN_IRQ));
}

/* TryWrite in a short critical section: the ISR uses the same instance. */
static SPL_Status SendLocked(const FDCAN_FrameTypeDef *f)
{
    uint32_t primask = __get_PRIMASK();
    SPL_Status st;

    __disable_irq();
    st = FDCAN_TryWrite(FDCAN1, f, (uint32_t *)0);
    __set_PRIMASK(primask);
    return st;
}

int main(void)
{
    FDCAN_FrameTypeDef f = {0};
    uint32_t t0;
    uint32_t elapsed;
    uint32_t ecr;
    uint32_t i;
    uint8_t ok;

    Ex_Init();
    Ex_Print("\r\nFDCAN_FastPath: fast IR accessors in the RX ISR, internal loop-back\r\n");

    /* DWT cycle counter for the handler timing (CMSIS core registers, no driver). */
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0U;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;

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
    ecr = FDCAN_FastReadEcr(FDCAN1); /* single owner of the ECR read in this program */

    Ex_Print("sent ");
    Ex_PrintU32(FRAMES);
    Ex_Print(", received ");
    Ex_PrintU32(g_rx_count);
    Ex_Print(", sequence errors ");
    Ex_PrintU32(g_seq_errors);
    Ex_Print(", ");
    Ex_PrintU32(elapsed);
    Ex_Print(" ms\r\n");
    Ex_Print("RX ISR cycles min ");
    Ex_PrintU32(g_isr_min);
    Ex_Print(" max ");
    Ex_PrintU32(g_isr_max);
    Ex_Print(" (SYSCLK 16 MHz), TEC ");
    Ex_PrintU32((ecr & FDCAN_ECR_TEC_Msk) >> FDCAN_ECR_TEC_Pos);
    Ex_Print("\r\n");
    ok = ((g_rx_count == FRAMES) && (g_seq_errors == 0U) && ((ecr & FDCAN_ECR_TEC_Msk) == 0U)) ? 1U
                                                                                               : 0U;
    Ex_Print((ok != 0U) ? "fast path OK\r\n" : "FAILED\r\n");

    for (;;)
    {
        Ex_LedToggle(); /* slow blink = all OK, fast blink = a check failed */
        Ex_DelayMs((ok != 0U) ? 1000U : 100U);
    }
}
