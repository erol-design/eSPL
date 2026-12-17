/* SPDX-License-Identifier: MIT */
/* FDCAN_Loopback: FDCAN1 in internal loop-back mode (no pins, no transceiver, no bus) at
 * 500 kbit/s. Classic frames with 11-bit and 29-bit identifiers go through three acceptance
 * filters; the example checks where each frame lands:
 *
 *   std filter 0  DUAL  0x123 or 0x456         -> RX FIFO 0
 *   std filter 1  MASK  0x200 / mask 0x700     -> RX FIFO 1 (IDs 0x200..0x2FF)
 *   ext filter 0  RANGE 0x18FF0000..0x18FFFFFF -> RX FIFO 0
 *   any other ID                               -> rejected (nonmatch_std / nonmatch_ext REJECT)
 *   remote frames                              -> rejected (reject_remote_std / _ext = 1)
 *
 * Every received frame is compared with the sent one: identifier, IDE, length, data and the
 * index of the filter that matched (FIDX).
 *
 * Clock: FDCAN kernel clock = HSE 24 MHz crystal (FDCANSEL = HSE, also the reset value).
 *   nominal  24 MHz / 3 = 8 MHz tq, 1 + 13 + 2 = 16 tq -> 500 kbit/s, sample point 87.5 %
 * Internal loop-back would also run from HSI16, but the series uses one accurate clock for every
 * FDCAN example: the same settings then work unchanged on a real bus (see FDCAN_Normal).
 *
 * Shows: the bring-up order RequestInit -> InitReady == 1 -> SetNominalTiming -> Configure ->
 * filters -> SetTestMode -> LeaveInit -> InitReady == 0 (INIT crosses clock domains, so both
 * InitReady polls are bounded). Caller duties done here: HSE started and ready, FDCAN kernel
 * clock selected before the bus clock is enabled, kernel frequency read back
 * (RCC_GetKernelClock) and compared with the timing assumption, CKDIV checked at its reset value
 * /1 (shared by all instances; the driver has no API for it). Configure zeroes the filters, so
 * they are written after it. The nonmatch policy is chosen explicitly (CCL-2 CAN-03d): a zeroed
 * FDCAN_ConfigTypeDef would accept every unknown ID into FIFO 0. Message lost is not reported by
 * TryRead: FDCAN_RxFifoStatus is checked at the end. */
#include "ex_board.h"

#define NO_FIFO 0xFFU /* expected: rejected by the filters */
#define INIT_TIMEOUT_MS 10U

typedef struct
{
    uint32_t id;
    uint8_t ide;
    uint8_t rtr;
    uint8_t length;
    uint8_t fifo;         /* expected RX FIFO, or NO_FIFO */
    uint8_t filter_index; /* expected FIDX */
} LoopCase;

/* Bounded poll of CCCR.INIT (RM0440 44.4.6 note: the read-back follows after the clock-domain
 * synchronisation). */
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

    /* HSE crystal X3 (HSEBYP = 0). BUSY: HSERDY still falling after an earlier HSEON = 0. */
    EX_WAIT(RCC_SetHseBypass(0U), 10U);
    EX_CHECK(RCC_StartOsc(RCC_OSC_HSE));
    EX_WAIT_FLAG(RCC_GetOscReady(RCC_OSC_HSE, &ready), ready, 200U); /* no crystal: stops */

    /* Kernel clock first, bus clock second: the selector must not change while FDCAN runs. */
    EX_CHECK(RCC_SetKernelClock(RCC_KERNEL_FDCAN, RCC_KCLK_HSE));
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_FDCAN));

    /* Direct register read, no driver API: CKDIV divides the kernel clock of all instances. The
     * timing below assumes its reset value (divide by 1). */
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
    FDCAN_ConfigTypeDef cfg;
    FDCAN_FilterTypeDef flt;

    CanClock();

    /* After reset INIT is already 1 (accepted); BUSY only with pending TX requests. */
    EX_WAIT(FDCAN_RequestInit(FDCAN1), 10U);
    WaitInit(1U);

    nt.prescaler = 3U; /* 24 MHz / 3 = 8 MHz time quantum */
    nt.seg1 = 13U;     /* sync 1 + 13 = 14 tq before the sample point */
    nt.seg2 = 2U;      /* 16 tq per bit -> 500 kbit/s, sample point 14 / 16 = 87.5 % */
    nt.sjw = 2U;
    EX_CHECK(FDCAN_SetNominalTiming(FDCAN1, &nt));

    cfg.std_filter_count = 2U;
    cfg.ext_filter_count = 1U;
    cfg.nonmatch_std = FDCAN_NONMATCH_REJECT;
    cfg.nonmatch_ext = FDCAN_NONMATCH_REJECT;
    cfg.reject_remote_std = 1U;
    cfg.reject_remote_ext = 1U;
    cfg.tx_queue = 0U; /* TX FIFO: frames leave in write order */
    cfg.fd_enable = 0U;
    cfg.brs_enable = 0U;
    EX_CHECK(FDCAN_Configure(FDCAN1, &cfg)); /* zeroes the filters: set them afterwards */

    flt.type = FDCAN_FILTER_DUAL;
    flt.action = FDCAN_FILTER_TO_FIFO0;
    flt.id1 = 0x123U;
    flt.id2 = 0x456U;
    EX_CHECK(FDCAN_SetStdFilter(FDCAN1, 0U, &flt));
    flt.type = FDCAN_FILTER_MASK;
    flt.action = FDCAN_FILTER_TO_FIFO1;
    flt.id1 = 0x200U; /* filter */
    flt.id2 = 0x700U; /* mask: bits 10..8 must match */
    EX_CHECK(FDCAN_SetStdFilter(FDCAN1, 1U, &flt));
    flt.type = FDCAN_FILTER_RANGE;
    flt.action = FDCAN_FILTER_TO_FIFO0;
    flt.id1 = 0x18FF0000UL;
    flt.id2 = 0x18FFFFFFUL;
    EX_CHECK(FDCAN_SetExtFilter(FDCAN1, 0U, &flt));

    /* Internal loop-back: TX is fed back inside the controller, FDCAN1_TX stays recessive and
     * no pin is configured. */
    EX_CHECK(FDCAN_SetTestMode(FDCAN1, FDCAN_MODE_INT_LOOPBACK));
    EX_CHECK(FDCAN_LeaveInit(FDCAN1));
    WaitInit(0U);
}

static uint8_t FifosEmpty(void)
{
    uint32_t fill0 = 0U;
    uint32_t fill1 = 0U;
    uint8_t lost0 = 0U;
    uint8_t lost1 = 0U;

    EX_CHECK(FDCAN_RxFifoStatus(FDCAN1, 0U, &fill0, &lost0));
    EX_CHECK(FDCAN_RxFifoStatus(FDCAN1, 1U, &fill1, &lost1));
    return ((fill0 == 0U) && (fill1 == 0U) && (lost0 == 0U) && (lost1 == 0U)) ? 1U : 0U;
}

static uint8_t RunCase(const LoopCase *c, uint32_t n)
{
    FDCAN_FrameTypeDef tx = {0};
    FDCAN_FrameTypeDef rx = {0};
    uint8_t ok = 1U;
    uint32_t i;

    tx.id = c->id;
    tx.ide = c->ide;
    tx.rtr = c->rtr;
    tx.length = c->length; /* remote frame: length only gives the DLC, no data bytes */
    for (i = 0U; (c->rtr == 0U) && (i < c->length); i++)
    {
        tx.data[i] = (uint8_t)((n << 4U) + i);
    }
    EX_WAIT(FDCAN_TryWrite(FDCAN1, &tx, (uint32_t *)0), 10U);

    Ex_Print((c->ide != 0U) ? "  ext " : "  std ");
    Ex_PrintHex(c->id);
    Ex_Print((c->rtr != 0U) ? " RTR" : "    ");
    if (c->fifo == NO_FIFO)
    {
        /* A frame lasts < 0.3 ms at 500 kbit/s: after 2 ms both FIFOs must still be empty. */
        Ex_DelayMs(2U);
        ok = FifosEmpty();
        Ex_Print(" -> rejected");
    }
    else
    {
        EX_WAIT(FDCAN_TryRead(FDCAN1, (uint32_t)c->fifo, &rx), 10U);
        if ((rx.id != tx.id) || (rx.ide != tx.ide) || (rx.rtr != 0U) || (rx.fdf != 0U) ||
            (rx.length != tx.length) || (rx.filter_index != c->filter_index))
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
        Ex_Print(" -> FIFO ");
        Ex_PrintU32(c->fifo);
        Ex_Print(" filter ");
        Ex_PrintU32(rx.filter_index);
        Ex_Print(" len ");
        Ex_PrintU32(rx.length);
    }
    Ex_Print((ok != 0U) ? "  OK\r\n" : "  FAILED\r\n");
    return ok;
}

int main(void)
{
    static const LoopCase cases[] = {
        {0x123UL, 0U, 0U, 8U, 0U, 0U},           /* std filter 0, first ID */
        {0x456UL, 0U, 0U, 3U, 0U, 0U},           /* std filter 0, second ID */
        {0x2A5UL, 0U, 0U, 8U, 1U, 1U},           /* std filter 1 (mask) */
        {0x200UL, 0U, 0U, 0U, 1U, 1U},           /* std filter 1, zero-length frame */
        {0x18FF1234UL, 1U, 0U, 8U, 0U, 0U},      /* ext filter 0 (range) */
        {0x7FFUL, 0U, 0U, 8U, NO_FIFO, 0U},      /* no std filter matches */
        {0x00ABCDEFUL, 1U, 0U, 4U, NO_FIFO, 0U}, /* no ext filter matches */
        {0x123UL, 0U, 1U, 2U, NO_FIFO, 0U},      /* remote frame on a known ID: RRFS rejects */
    };
    uint8_t all_ok = 1U;
    uint32_t i;

    Ex_Init();
    Ex_Print("\r\nFDCAN_Loopback: FDCAN1 internal loop-back, 500 kbit/s, kernel clock HSE\r\n");
    CanSetup();

    for (i = 0U; i < (sizeof(cases) / sizeof(cases[0])); i++)
    {
        if (RunCase(&cases[i], i) == 0U)
        {
            all_ok = 0U;
        }
    }

    /* Message lost is not reported by TryRead: check both FIFOs explicitly. */
    if (FifosEmpty() == 0U)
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
