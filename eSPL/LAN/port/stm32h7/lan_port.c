/* LAN port for the STM32H7 Ethernet MAC (see lan_port.h). */
#include <stddef.h>
#include "lan_port.h"
#include "lan_rand.h"
#include "stm32h7_rng.h"

static ETH_Handle *g_eth;
static uint8_t *g_txb;
static uint32_t g_txs;

/* RATIONALE: the driver answers SPL_ERR_STATE for a stopped (ETH_Stop), aborted (ETH_Abort) or never started handle only
 * through SPL_REQUIRE, which is compiled out at SPL_CHECK_FAST. Without this check a FAST build would queue frames on, or
 * re-arm Rx descriptors of, a handle whose DMA may still run (ETH_Stop timeout) or that is no longer valid. h->running is
 * set only by ETH_Start (handle initialised, rings valid) and cleared by ETH_Stop and ETH_Abort, so it is the one driver
 * field the port reads (plain if, every check level). */
static uint32_t Lan_Running(void)
{
    return ((g_eth != NULL) && (g_eth->running != 0U)) ? 1U : 0U;
}

LAN_PortStatus lan_port_attach(ETH_Handle *h, uint8_t *tx_buffers, uint32_t tx_stride)
{
    g_eth = NULL;
    g_txb = NULL;
    g_txs = 0U;
    /* RATIONALE: lan_low_output copies up to ETH_FRAME_MAX bytes into a slot; a shorter stride would overwrite the next Tx
     * buffer, which may still be queued on the DMA (a frame in flight corrupted without any error) */
    if ((h == NULL) || (tx_buffers == NULL) || (tx_stride < ETH_FRAME_MAX))
    {
        return LAN_PORT_FATAL;
    }
    g_eth = h;
    g_txb = tx_buffers;
    g_txs = tx_stride;
    return LAN_PORT_OK;
}

uint32_t lan_port_max_frame(void)
{
    return ETH_FRAME_MAX;
}

uint32_t lan_port_tx_ring(void)
{
    return (g_eth != NULL) ? g_eth->tx_count : 0U;
}

uint8_t *lan_port_tx_slot(void)
{
    /* every descriptor in use: the slot at tx_head still belongs to the oldest queued frame (the DMA may read it) */
    if ((Lan_Running() == 0U) || (g_eth->tx_used >= g_eth->tx_count))
    {
        return NULL;
    }
    return &g_txb[g_eth->tx_head * g_txs];
}

LAN_PortStatus lan_port_tx_submit(uint8_t *buf, uint32_t len)
{
    SPL_Status s;

    if (Lan_Running() == 0U)
    {
        return LAN_PORT_FATAL;
    }
    s = ETH_TxSubmit(g_eth, buf, len);
    if (s == SPL_OK)
    {
        return LAN_PORT_OK;
    }
    return (s == SPL_WOULD_BLOCK) ? LAN_PORT_FULL : LAN_PORT_FATAL;
}

/* no cheap query in the H7 driver yet: always "maybe", the full lan_port_rx_poll / lan_port_tx_reclaim decides (same
 * behaviour as before these hints existed) */
uint32_t lan_port_rx_ready(void)
{
    return 1U;
}

uint32_t lan_port_tx_done(void)
{
    return 1U;
}

LAN_PortStatus lan_port_tx_reclaim(void)
{
    const uint8_t *b = NULL;
    uint32_t st = 0U;
    SPL_Status s;

    if (Lan_Running() == 0U)
    {
        return LAN_PORT_NONE; /* ETH_Stop reset the rings (nothing left to return); after ETH_Abort the rings are invalid */
    }
    s = ETH_TxReclaim(g_eth, &b, &st);
    if (s == SPL_OK)
    {
        return LAN_PORT_OK;
    }
    return (s == SPL_ERR_HW) ? LAN_PORT_HW : LAN_PORT_NONE; /* WOULD_BLOCK, STATE, PARAM: nothing was returned */
}

LAN_PortStatus lan_port_rx_poll(uint8_t **buf, uint32_t *len)
{
    uint32_t st = 0U;
    SPL_Status s;

    if (Lan_Running() == 0U)
    {
        return LAN_PORT_FATAL;
    }
    s = ETH_RxPoll(g_eth, buf, len, &st);
    if (s == SPL_OK)
    {
        return LAN_PORT_OK;
    }
    if (s == SPL_ERR_HW)
    {
        return LAN_PORT_HW;
    }
    return (s == SPL_WOULD_BLOCK) ? LAN_PORT_NONE : LAN_PORT_FATAL;
}

void lan_port_rx_release(void)
{
    /* RATIONALE: at FAST the driver does not refuse a release with nothing held; it would re-arm a descriptor the DMA may
     * own. rx_held is set by ETH_RxPoll (OK / HW) and cleared by ETH_RxRelease, ETH_Stop and ETH_Init. */
    if ((Lan_Running() != 0U) && (g_eth->rx_held != 0U))
    {
        (void)ETH_RxRelease(g_eth);
    }
}

LAN_PortStatus lan_port_tx_submit2(uint8_t *buf, uint32_t len, uint8_t *buf2, uint32_t len2)
{
    (void)buf;
    (void)len;
    (void)buf2;
    (void)len2;
    return LAN_PORT_FATAL; /* copy only: see lan_port.h */
}

uint32_t lan_port_rx_zero_copy(void)
{
    return 0U; /* copy only: see lan_port.h */
}

uint32_t lan_port_rx_buf_size(void)
{
    return 0U;
}

LAN_PortStatus lan_port_rx_swap(uint8_t *buf)
{
    (void)buf;
    return LAN_PORT_FATAL; /* copy only: see lan_port.h */
}

uint32_t lan_port_tx_zero_copy(void)
{
    return 0U; /* copy only: see lan_port.h */
}

uint32_t lan_port_tx_ref_ok(const void *buf, uint32_t len)
{
    (void)buf;
    (void)len;
    return 0U; /* copy only: see lan_port.h */
}

uint32_t lan_port_tx_inflight(void)
{
    return (g_eth != NULL) ? g_eth->tx_used : 0U;
}

uint32_t lan_port_tx_csum_offload(void)
{
    /* tx_cic is set by ETH_Init from ETH_Config.offload and ORed into every TDES3 by ETH_TxSubmit */
    return ((g_eth != NULL) && (g_eth->tx_cic != 0U)) ? 1U : 0U;
}

uint32_t lan_port_rx_csum(void)
{
    uint32_t r = ETH_RXCSUM_NONE;

    /* the driver reads the RDES1 write-back of the held frame; no handle or nothing held: not checked */
    if ((g_eth == NULL) || (ETH_RxGetCsum(g_eth, &r) != SPL_OK))
    {
        return LAN_RXCSUM_NONE;
    }
    return (r == ETH_RXCSUM_OK) ? LAN_RXCSUM_OK : ((r == ETH_RXCSUM_BAD) ? LAN_RXCSUM_BAD : LAN_RXCSUM_NONE);
}

/* lan_rand.h: one word from the RNG (the application enables its clocks and RNG_Enable). RNG_TryRead answers WOULD_BLOCK until a
 * word is ready (about 40 RNG clock periods); the bounded retry covers that, an RNG error (seed / clock) returns -1. */
int lan_port_random(uint32_t *out)
{
    uint32_t n;

    for (n = 0U; n < 2000U; n++)
    {
        SPL_Status st = RNG_TryRead(out);
        if (st == SPL_OK)
        {
            return 0;
        }
        if (st != SPL_WOULD_BLOCK)
        {
            return -1;
        }
    }
    return -1;
}
