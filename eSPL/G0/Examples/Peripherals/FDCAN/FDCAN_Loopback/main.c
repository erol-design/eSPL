/* SPDX-License-Identifier: MIT */
/* FDCAN_Loopback: FDCAN1 in internal loop-back mode (no pins, no transceiver, no bus) at
 * 500 kbit/s. Sends classic frames with 11-bit and 29-bit identifiers through three acceptance
 * filters and checks where each frame lands:
 *
 *   std filter 0  DUAL  0x123 or 0x456         -> RX FIFO 0
 *   std filter 1  MASK  0x200 / mask 0x700     -> RX FIFO 1 (IDs 0x200..0x2FF)
 *   ext filter 0  RANGE 0x18FF0000..0x18FFFFFF -> RX FIFO 0
 *   any other ID                               -> rejected (nonmatch_std / nonmatch_ext REJECT)
 *
 * Every received frame is compared with the sent one: identifier, IDE, length, data and the
 * index of the filter that matched.
 *
 * Shows: the bring-up order RequestInit -> InitReady == 1 -> SetNominalTiming -> Configure ->
 * filters -> SetTestMode -> LeaveInit -> InitReady == 0 (INIT crosses clock domains, so both
 * InitReady polls are bounded). Caller duties done here: FDCAN kernel clock (PCLK, 16 MHz after
 * reset) and bus clock, CKDIV checked at its reset value /1 (the driver never writes it). The
 * nonmatch policy is chosen explicitly: a zero-initialised FDCAN_ConfigTypeDef would accept every
 * unknown ID into FIFO 0. Internal loop-back keeps FDCAN_TX recessive, so HSI16 is accurate
 * enough; a real bus needs a crystal (see FDCAN_Normal). */
#include "ex_board.h"

#if SPL_G0_HAS_FDCAN

#define CAN_KERNEL_HZ 16000000UL
#define NO_FIFO 0xFFU /* expected: rejected by the filters */

typedef struct
{
    uint32_t id;
    uint8_t ide;
    uint8_t length;
    uint8_t fifo;         /* expected RX FIFO, or NO_FIFO */
    uint8_t filter_index; /* expected FIDX */
} LoopCase;

/* Bounded poll of INIT (RM0444 36.4.6: the read-back follows after clock-domain sync). */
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

    /* Caller duties: kernel clock source (CCIPR2.FDCANSEL), bus clock, and the shared CKDIV.
     * There is no SPL API for CKDIV; this example relies on its reset value (divide by 1). */
    EX_CHECK(RCC_SetKernelClock(RCC_KERNEL_FDCAN, RCC_KSRC_PCLK));
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_FDCAN));
    if ((FDCAN_CONFIG->CKDIV & FDCAN_CKDIV_PDIV_Msk) != 0U)
    {
        Ex_Fatal(SPL_ERR_STATE, (uint32_t)__LINE__);
    }
    /* The timing values below assume 16 MHz: stop visibly if the clock tree differs. */
    EX_CHECK(RCC_GetKernelClock(RCC_KERNEL_FDCAN, 0U, &hz));
    if (hz != CAN_KERNEL_HZ)
    {
        Ex_Fatal(SPL_ERR_STATE, (uint32_t)__LINE__);
    }

    EX_WAIT(FDCAN_RequestInit(FDCAN1), 10U);
    WaitInit(1U);

    /* 16 MHz / 2 = 8 MHz time quantum; 1 + 13 + 2 = 16 tq -> 500 kbit/s, sample point 87.5 %. */
    nt.prescaler = 2U;
    nt.seg1 = 13U;
    nt.seg2 = 2U;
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

    /* Internal loop-back: TX is fed back inside the controller, FDCAN_TX stays recessive. */
    EX_CHECK(FDCAN_SetTestMode(FDCAN1, FDCAN_MODE_INT_LOOPBACK));
    EX_CHECK(FDCAN_LeaveInit(FDCAN1));
    WaitInit(0U);
}

static uint8_t RunCase(const LoopCase *c, uint32_t n)
{
    FDCAN_FrameTypeDef tx = {0};
    FDCAN_FrameTypeDef rx = {0};
    uint8_t ok = 1U;
    uint32_t i;

    tx.id = c->id;
    tx.ide = c->ide;
    tx.length = c->length;
    for (i = 0U; i < c->length; i++)
    {
        tx.data[i] = (uint8_t)((n << 4U) + i);
    }
    EX_WAIT(FDCAN_TryWrite(FDCAN1, &tx, (uint32_t *)0), 10U);

    Ex_Print((c->ide != 0U) ? "  ext " : "  std ");
    Ex_PrintHex(c->id);
    if (c->fifo == NO_FIFO)
    {
        /* One frame lasts < 0.3 ms at 500 kbit/s: after 2 ms both FIFOs must still be empty. */
        Ex_DelayMs(2U);
        if ((FDCAN_TryRead(FDCAN1, 0U, &rx) != SPL_WOULD_BLOCK) ||
            (FDCAN_TryRead(FDCAN1, 1U, &rx) != SPL_WOULD_BLOCK))
        {
            ok = 0U;
        }
        Ex_Print(" -> rejected");
    }
    else
    {
        EX_WAIT(FDCAN_TryRead(FDCAN1, (uint32_t)c->fifo, &rx), 10U);
        if ((rx.id != tx.id) || (rx.ide != tx.ide) || (rx.length != tx.length) || (rx.fdf != 0U) ||
            (rx.filter_index != c->filter_index))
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
        {0x123UL, 0U, 8U, 0U, 0U},          /* std filter 0, first ID */
        {0x456UL, 0U, 3U, 0U, 0U},          /* std filter 0, second ID */
        {0x2A5UL, 0U, 8U, 1U, 1U},          /* std filter 1 (mask) */
        {0x200UL, 0U, 0U, 1U, 1U},          /* std filter 1, zero-length frame */
        {0x18FF1234UL, 1U, 8U, 0U, 0U},     /* ext filter 0 (range) */
        {0x7FFUL, 0U, 8U, NO_FIFO, 0U},     /* no std filter matches */
        {0x00ABCDEFUL, 1U, 4U, NO_FIFO, 0U} /* no ext filter matches */
    };
    uint8_t all_ok = 1U;
    uint8_t lost = 0U;
    uint32_t fill = 0U;
    uint32_t i;

    Ex_Init();
    Ex_Print("\r\nFDCAN_Loopback: FDCAN1 internal loop-back, 500 kbit/s\r\n");
    CanSetup();

    for (i = 0U; i < (sizeof(cases) / sizeof(cases[0])); i++)
    {
        if (RunCase(&cases[i], i) == 0U)
        {
            all_ok = 0U;
        }
    }

    /* Message lost is not reported by TryRead: check it explicitly. */
    EX_CHECK(FDCAN_RxFifoStatus(FDCAN1, 0U, &fill, &lost));
    if ((lost != 0U) || (fill != 0U))
    {
        all_ok = 0U;
    }
    EX_CHECK(FDCAN_RxFifoStatus(FDCAN1, 1U, &fill, &lost));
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

#else /* SPL_G0_HAS_FDCAN */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nFDCAN_Loopback: needs a SKU with FDCAN (STM32G0B1 / G0C1)\r\n");
    for (;;)
    {
    }
}

#endif /* SPL_G0_HAS_FDCAN */
