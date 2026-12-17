/* SPDX-License-Identifier: MIT */
/* FDCAN_FdBrs: CAN FD frames with bit rate switch in FDCAN1 internal loop-back (no pins).
 * Nominal (arbitration) phase 500 kbit/s, data phase 2 Mbit/s, kernel clock PCLK 16 MHz.
 * Sends FD frames of 12, 32 and 64 bytes with BRS, one 64-byte FD frame without BRS and one
 * classic frame, and compares every received frame (ID, FDF, BRS, length, DLC, data).
 *
 *   nominal  16 MHz / 2 = 8 MHz tq, 1 + 13 + 2 = 16 tq -> 500 kbit/s, sample point 87.5 %
 *   data     16 MHz / 1 = 16 MHz tq, 1 + 5 + 2 = 8 tq  -> 2 Mbit/s,   sample point 75 %
 *
 * Shows: FDCAN_Configure with fd_enable / brs_enable, FDCAN_SetDataTiming (DBTP + TDCR) after
 * Configure, FDCAN_LengthToDlc (FD lengths are 0..8, 12, 16, 20, 24, 32, 48, 64 only; other
 * lengths return SPL_ERR_PARAM) and per-frame fdf / brs. Transceiver delay compensation (TDC):
 * in the data phase the transmitter samples its own bit through the transceiver loop (TX pin ->
 * transceiver -> RX pin, typically 100..250 ns), which is a large part of a 500 ns bit at
 * 2 Mbit/s. With TDC on, the secondary sample point is the measured loop delay plus TDCO; TDCO is
 * set to the data sample point (prescaler x (1 + seg1) = 6 mtq). In internal loop-back the delay
 * is near zero, so the example runs with or without TDC; on a real bus at >= 1 Mbit/s data rate
 * TDC is normally required and TDCO / TDCF must follow the transceiver data sheet. */
#include "ex_board.h"

#if SPL_G0_HAS_FDCAN

#define CAN_KERNEL_HZ 16000000UL

typedef struct
{
    uint32_t id;
    uint8_t fdf;
    uint8_t brs;
    uint8_t length;
} FdCase;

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
    FDCAN_DataTimingTypeDef dt;
    FDCAN_ConfigTypeDef cfg;
    FDCAN_FilterTypeDef flt;
    uint32_t hz = 0U;

    /* Caller duties: kernel clock, bus clock, CKDIV (reset value /1, no SPL API). */
    EX_CHECK(RCC_SetKernelClock(RCC_KERNEL_FDCAN, RCC_KSRC_PCLK));
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_FDCAN));
    if ((FDCAN_CONFIG->CKDIV & FDCAN_CKDIV_PDIV_Msk) != 0U)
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

    nt.prescaler = 2U;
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
    cfg.fd_enable = 1U;  /* CCCR.FDOE: FD frames allowed */
    cfg.brs_enable = 1U; /* CCCR.BRSE: bit rate switch allowed */
    EX_CHECK(FDCAN_Configure(FDCAN1, &cfg));

    dt.prescaler = 1U;
    dt.seg1 = 5U;
    dt.seg2 = 2U;
    dt.sjw = 2U;
    dt.tdc = 1U;
    dt.tdc_offset = 6U; /* = data sample point: prescaler x (1 + seg1) */
    dt.tdc_filter = 0U; /* TDCF 0: no glitch filter window */
    EX_CHECK(FDCAN_SetDataTiming(FDCAN1, &dt));

    flt.type = FDCAN_FILTER_RANGE;
    flt.action = FDCAN_FILTER_TO_FIFO0;
    flt.id1 = 0x100U;
    flt.id2 = 0x1FFU;
    EX_CHECK(FDCAN_SetStdFilter(FDCAN1, 0U, &flt));

    EX_CHECK(FDCAN_SetTestMode(FDCAN1, FDCAN_MODE_INT_LOOPBACK));
    EX_CHECK(FDCAN_LeaveInit(FDCAN1));
    WaitInit(0U);
}

static uint8_t RunCase(const FdCase *c)
{
    FDCAN_FrameTypeDef tx = {0};
    FDCAN_FrameTypeDef rx = {0};
    uint8_t dlc = 0U;
    uint8_t ok = 1U;
    uint32_t i;

    tx.id = c->id;
    tx.fdf = c->fdf;
    tx.brs = c->brs;
    tx.length = c->length;
    for (i = 0U; i < c->length; i++)
    {
        tx.data[i] = (uint8_t)(0xA5U ^ i);
    }
    EX_CHECK(FDCAN_LengthToDlc((uint32_t)c->length, c->fdf, &dlc));
    EX_WAIT(FDCAN_TryWrite(FDCAN1, &tx, (uint32_t *)0), 10U);
    EX_WAIT(FDCAN_TryRead(FDCAN1, 0U, &rx), 10U);

    if ((rx.id != tx.id) || (rx.ide != 0U) || (rx.fdf != tx.fdf) || (rx.brs != tx.brs) ||
        (rx.length != tx.length) || (rx.dlc != dlc))
    {
        ok = 0U;
    }
    for (i = 0U; i < tx.length; i++)
    {
        if (rx.data[i] != tx.data[i])
        {
            ok = 0U;
        }
    }
    Ex_Print((c->fdf != 0U) ? "  FD     " : "  classic");
    Ex_Print((c->brs != 0U) ? " BRS" : "    ");
    Ex_Print(" len ");
    Ex_PrintU32(rx.length);
    Ex_Print(" DLC ");
    Ex_PrintU32(rx.dlc);
    Ex_Print((ok != 0U) ? "  OK\r\n" : "  FAILED\r\n");
    return ok;
}

int main(void)
{
    static const FdCase cases[] = {
        {0x101UL, 1U, 1U, 12U}, {0x102UL, 1U, 1U, 32U}, {0x103UL, 1U, 1U, 64U},
        {0x104UL, 1U, 0U, 64U}, /* FD without bit rate switch: whole frame at 500 kbit/s */
        {0x105UL, 0U, 0U, 8U},  /* classic frame on the same FD-enabled controller */
    };
    uint8_t all_ok = 1U;
    uint8_t lost = 0U;
    uint32_t fill = 0U;
    uint32_t i;

    Ex_Init();
    Ex_Print("\r\nFDCAN_FdBrs: FD 500 kbit/s / 2 Mbit/s BRS, internal loop-back\r\n");
    CanSetup();

    for (i = 0U; i < (sizeof(cases) / sizeof(cases[0])); i++)
    {
        if (RunCase(&cases[i]) == 0U)
        {
            all_ok = 0U;
        }
    }
    EX_CHECK(FDCAN_RxFifoStatus(FDCAN1, 0U, &fill, &lost));
    if (lost != 0U)
    {
        all_ok = 0U;
    }
    Ex_Print((all_ok != 0U) ? "all frames OK\r\n" : "FAILED\r\n");

    for (;;)
    {
        Ex_LedToggle(); /* slow blink = all OK, fast blink = a check failed */
        Ex_DelayMs((all_ok != 0U) ? 1000U : 100U);
    }
}

#else /* SPL_G0_HAS_FDCAN */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nFDCAN_FdBrs: needs a SKU with FDCAN (STM32G0B1 / G0C1)\r\n");
    for (;;)
    {
    }
}

#endif /* SPL_G0_HAS_FDCAN */
