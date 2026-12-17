/* SPDX-License-Identifier: MIT */
/* FDCAN_FdBrs: CAN FD frames with bit rate switch in FDCAN1 internal loop-back (no pins).
 * Nominal (arbitration) phase 500 kbit/s, data phase 2 Mbit/s, kernel clock HSE 24 MHz:
 *
 *   nominal  24 MHz / 3 = 8 MHz tq,  1 + 13 + 2 = 16 tq -> 500 kbit/s, sample point 87.5 %
 *   data     24 MHz / 1 = 24 MHz tq, 1 + 8 + 3  = 12 tq -> 2 Mbit/s,   sample point 75 %
 *
 * Sends FD frames of 12, 32 and 64 bytes with BRS, one 64-byte FD frame without BRS, one 20-byte
 * FD frame with a 29-bit ID and one classic frame, and compares every received frame (ID, IDE,
 * FDF, BRS, length, raw DLC, data). The DLC helpers are exercised too: FD lengths are 0..8, 12,
 * 16, 20, 24, 32, 48, 64 only; FDCAN_LengthToDlc refuses 33 with SPL_ERR_PARAM, and
 * FDCAN_DlcToLength maps DLC 9..15 to 8 bytes for a classic frame.
 *
 * Transceiver delay compensation (TDC): in the data phase the transmitter checks its own bits
 * through the transceiver loop (TX pin -> transceiver -> RX pin, typically 100..250 ns), which
 * is a large part of a 500 ns bit at 2 Mbit/s. With TDC on, the secondary sample point is the
 * measured loop delay plus TDCO; TDCO is set to the data sample point, prescaler x (1 + seg1) =
 * 9 mtq (Bosch M_CAN recommendation; the board test firmware ran these values on silicon). In
 * internal loop-back the delay is near zero, so the frames pass with or without TDC; on a real
 * bus at >= 1 Mbit/s data rate TDC is normally required and TDCO / TDCF follow the transceiver
 * data sheet. TDC needs a data prescaler of 1 or 2 (RM0440, transmitter delay
 * compensation; the driver does not check it).
 *
 * Shows: FDCAN_Configure with fd_enable / brs_enable (BRSE needs FDOE), FDCAN_SetDataTiming
 * (DBTP + TDCR) after Configure and before LeaveInit, per-frame fdf / brs, data bit rate >=
 * nominal bit rate chosen by the caller (the driver does not check it). Clock bring-up as in
 * FDCAN_Loopback. */
#include "ex_board.h"

#define INIT_TIMEOUT_MS 10U

typedef struct
{
    uint32_t id;
    uint8_t ide;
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
        if (Ex_Expired(t0, INIT_TIMEOUT_MS) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
        EX_CHECK(FDCAN_InitReady(FDCAN1, &ready));
    }
}

static void CanClock(void)
{
    uint8_t ready = 0U;
    uint32_t hz = 0U;

    EX_WAIT(RCC_SetHseBypass(0U), 10U); /* crystal X3 */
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
}

static void CanSetup(void)
{
    FDCAN_NominalTimingTypeDef nt;
    FDCAN_DataTimingTypeDef dt;
    FDCAN_ConfigTypeDef cfg;
    FDCAN_FilterTypeDef flt;

    CanClock();
    EX_WAIT(FDCAN_RequestInit(FDCAN1), 10U);
    WaitInit(1U);

    nt.prescaler = 3U;
    nt.seg1 = 13U;
    nt.seg2 = 2U;
    nt.sjw = 2U;
    EX_CHECK(FDCAN_SetNominalTiming(FDCAN1, &nt));

    cfg.std_filter_count = 1U;
    cfg.ext_filter_count = 1U;
    cfg.nonmatch_std = FDCAN_NONMATCH_REJECT;
    cfg.nonmatch_ext = FDCAN_NONMATCH_REJECT;
    cfg.reject_remote_std = 1U;
    cfg.reject_remote_ext = 1U;
    cfg.tx_queue = 0U;
    cfg.fd_enable = 1U;  /* CCCR.FDOE: FD frames allowed */
    cfg.brs_enable = 1U; /* CCCR.BRSE: bit rate switch allowed */
    EX_CHECK(FDCAN_Configure(FDCAN1, &cfg));

    dt.prescaler = 1U; /* 24 MHz data time quantum (TDC needs prescaler 1 or 2) */
    dt.seg1 = 8U;
    dt.seg2 = 3U; /* 12 tq -> 2 Mbit/s, sample point 9 / 12 = 75 % */
    dt.sjw = 3U;
    dt.tdc = 1U;
    dt.tdc_offset = 9U; /* = data sample point: prescaler x (1 + seg1) mtq */
    dt.tdc_filter = 0U; /* TDCF 0: no minimum loop-delay window */
    EX_CHECK(FDCAN_SetDataTiming(FDCAN1, &dt));

    flt.type = FDCAN_FILTER_RANGE;
    flt.action = FDCAN_FILTER_TO_FIFO0;
    flt.id1 = 0x100U;
    flt.id2 = 0x1FFU;
    EX_CHECK(FDCAN_SetStdFilter(FDCAN1, 0U, &flt));
    flt.id1 = 0x1F000000UL;
    flt.id2 = 0x1F0000FFUL;
    EX_CHECK(FDCAN_SetExtFilter(FDCAN1, 0U, &flt));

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
    tx.ide = c->ide;
    tx.fdf = c->fdf;
    tx.brs = c->brs;
    tx.length = c->length;
    for (i = 0U; i < c->length; i++)
    {
        tx.data[i] = (uint8_t)(0xA5U ^ i);
    }
    EX_CHECK(FDCAN_LengthToDlc((uint32_t)c->length, c->fdf, &dlc)); /* expected raw DLC */
    EX_WAIT(FDCAN_TryWrite(FDCAN1, &tx, (uint32_t *)0), 10U);
    EX_WAIT(FDCAN_TryRead(FDCAN1, 0U, &rx), 10U); /* a 64-byte BRS frame lasts ~0.4 ms */

    if ((rx.id != tx.id) || (rx.ide != tx.ide) || (rx.fdf != tx.fdf) || (rx.brs != tx.brs) ||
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
    Ex_Print((c->ide != 0U) ? "  ext" : "  std");
    Ex_Print((c->fdf != 0U) ? " FD     " : " classic");
    Ex_Print((c->brs != 0U) ? " BRS" : "    ");
    Ex_Print(" len ");
    Ex_PrintU32(rx.length);
    Ex_Print(" DLC ");
    Ex_PrintU32(rx.dlc);
    Ex_Print((ok != 0U) ? "  OK\r\n" : "  FAILED\r\n");
    return ok;
}

/* The helpers refuse what the frame format cannot carry instead of rounding it. */
static uint8_t DlcHelpers(void)
{
    uint8_t dlc = 0U;
    uint8_t length = 0U;
    uint8_t ok = 1U;

    if (FDCAN_LengthToDlc(33U, 1U, &dlc) != SPL_ERR_PARAM) /* no FD DLC for 33 bytes */
    {
        ok = 0U;
    }
    EX_CHECK(FDCAN_DlcToLength(15U, 0U, &length)); /* classic: DLC 9..15 = 8 bytes */
    if (length != 8U)
    {
        ok = 0U;
    }
    EX_CHECK(FDCAN_DlcToLength(15U, 1U, &length)); /* FD: DLC 15 = 64 bytes */
    if (length != 64U)
    {
        ok = 0U;
    }
    Ex_Print((ok != 0U) ? "  DLC helpers OK\r\n" : "  DLC helpers FAILED\r\n");
    return ok;
}

int main(void)
{
    static const FdCase cases[] = {
        {0x101UL, 0U, 1U, 1U, 12U},      {0x102UL, 0U, 1U, 1U, 32U}, {0x103UL, 0U, 1U, 1U, 64U},
        {0x104UL, 0U, 1U, 0U, 64U},      /* FD without bit rate switch: all at 500 kbit/s */
        {0x1F000042UL, 1U, 1U, 1U, 20U}, /* 29-bit ID, BRS */
        {0x105UL, 0U, 0U, 0U, 8U},       /* classic frame on the same FD-enabled controller */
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
    if (DlcHelpers() == 0U)
    {
        all_ok = 0U;
    }
    EX_CHECK(FDCAN_RxFifoStatus(FDCAN1, 0U, &fill, &lost));
    if ((lost != 0U) || (fill != 0U))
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
