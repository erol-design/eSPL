/* LAN port for the Nuvoton M460 EMAC0 (see lan_port.h). Same logic as port/stm32f4/lan_port.c (same driver API). */
#include <stddef.h>
#include "lan_port.h"
#include "lan_rand.h"

/* LAN_PORT_TX_STATUS_HOOK (optional, test builds): a function name; it gets the TDES0 status word of every reclaimed Tx
 * frame (collision count, late / excessive collision, carrier, deferral: the M460 GMAC has no MMC counters, HW_Feature
 * MMCSEL = 0, contract M-07). Not defined: no call. */
#ifdef LAN_PORT_TX_STATUS_HOOK
void LAN_PORT_TX_STATUS_HOOK(uint32_t tdes0);
#endif

static ETH_Handle *g_eth;
static uint8_t *g_txb;
static uint32_t g_txs;

/* RATIONALE: h->running is set only by ETH_Start (handle initialised, rings valid) and cleared by ETH_Stop and ETH_Abort.
 * The driver itself answers SPL_ERR_STATE for a handle that is not running, but the port checks the flag first so that a
 * stopped / aborted / never started MAC always maps to FATAL / NONE / NULL, independent of the driver's error order. */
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

LAN_PortStatus lan_port_tx_submit2(uint8_t *buf, uint32_t len, uint8_t *buf2, uint32_t len2)
{
    SPL_Status s;

    if (Lan_Running() == 0U)
    {
        return LAN_PORT_FATAL;
    }
    s = ETH_TxSubmit2(g_eth, buf, len, buf2, len2);
    if (s == SPL_OK)
    {
        return LAN_PORT_OK;
    }
    return (s == SPL_WOULD_BLOCK) ? LAN_PORT_FULL : LAN_PORT_FATAL;
}

/* ETH_RxReady / ETH_TxDone (E20 / E21): one descriptor read; a NULL or stopped handle answers 0 */
uint32_t lan_port_rx_ready(void)
{
    return ETH_RxReady(g_eth);
}

uint32_t lan_port_tx_done(void)
{
    return ETH_TxDone(g_eth);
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
#ifdef LAN_PORT_TX_STATUS_HOOK
    if ((s == SPL_OK) || (s == SPL_ERR_HW))
    {
        LAN_PORT_TX_STATUS_HOOK(st);
    }
#endif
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
    /* rx_held is set by ETH_RxPoll (OK / HW) and cleared by ETH_RxRelease, ETH_Stop and ETH_Init: release only what is held,
     * so a stray call never re-arms a descriptor the DMA may own. */
    if ((Lan_Running() != 0U) && (g_eth->rx_held != 0U))
    {
        (void)ETH_RxRelease(g_eth);
    }
}

/* Weak default of the application entropy hook: no source (TRNG out of scope), so lan_rand_init fails and the application
 * must not start TCP / DHCP / DNS (lan_rand.h). A product overrides it with a real hardware source. */
__attribute__((weak)) int lan_m460_entropy(uint32_t *out)
{
    (void)out;
    return -1;
}

/* Hardware entropy for lan_rand (LWIP_RAND, TCP ISN secret): one word from the application source. -1 (no source, source
 * error, out NULL): lan_rand counts it and the ISN secret is not set. */
int lan_port_random(uint32_t *out)
{
    if (out == NULL)
    {
        return -1;
    }
    return (lan_m460_entropy(out) == 0) ? 0 : -1;
}

/* M460 SRAM banks 0..2 (128 + 128 + 256 kB, contiguous, TRM 6.2.7). EMAC DMA reach measured on the board (2026-12-07,
 * M467_FixTest ETHREACH): every bank and the 0x1000_0000 alias work, flash gives a fatal bus error. The alias is still
 * refused here and in the driver (contract M-13): one address range for the DMA, the same window as ETH_TxSubmit. */
#define LAN_SRAM_START 0x20000000UL
#define LAN_SRAM_END 0x20080000UL

uint32_t lan_port_tx_zero_copy(void)
{
    return (g_eth != NULL) ? 1U : 0U;
}

uint32_t lan_port_tx_ref_ok(const void *buf, uint32_t len)
{
    /* uintptr_t, not uint32_t: on a 64-bit host build a cut address whose low 32 bits fall in the window was accepted (on
     * the Cortex-M4 both are the same 32-bit compare) */
    uintptr_t a = (uintptr_t)buf;

    if ((g_eth == NULL) || (buf == NULL) || (len == 0U) || (len > ETH_FRAME_MAX))
    {
        return 0U;
    }
    return ((a >= (uintptr_t)LAN_SRAM_START) && (a < (uintptr_t)LAN_SRAM_END) &&
            ((uintptr_t)len <= ((uintptr_t)LAN_SRAM_END - a)))
               ? 1U
               : 0U;
}

/* RATIONALE: tx_used is cleared by ETH_Stop and ETH_Init, not by ETH_Abort. After an abort the frames stay counted in
 * flight until ETH_Init, while lan_port_tx_reclaim answers NONE: lan_netif keeps their zero-copy pbufs referenced (the
 * DMA processes may still be stopping, m460_eth.h E16) and drops them as stale once ETH_Init has made tx_used 0. */
uint32_t lan_port_tx_inflight(void)
{
    return (g_eth != NULL) ? g_eth->tx_used : 0U;
}

uint32_t lan_port_rx_zero_copy(void)
{
    return ((g_eth != NULL) && (g_eth->rx_bufs != NULL)) ? 1U : 0U;
}

uint32_t lan_port_rx_buf_size(void)
{
    return (g_eth != NULL) ? g_eth->rx_buf_size : 0U;
}

LAN_PortStatus lan_port_rx_swap(uint8_t *buf)
{
    if (Lan_Running() == 0U)
    {
        return LAN_PORT_FATAL;
    }
    return (ETH_RxSwap(g_eth, buf) == SPL_OK) ? LAN_PORT_OK : LAN_PORT_FATAL;
}

uint32_t lan_port_tx_csum_offload(void)
{
    /* tx_cic is set by ETH_Init from ETH_Config.offload and ORed into every TDES0 by ETH_TxSubmit */
    return ((g_eth != NULL) && (g_eth->tx_cic != 0U)) ? 1U : 0U;
}

uint32_t lan_port_rx_csum(void)
{
    uint32_t r = ETH_RXCSUM_NONE;

    /* the driver reads the RDES0 status of the held frame; no handle, nothing held, or a handle after ETH_Abort (magic
     * cleared: SPL_ERR_STATE, no descriptor read) or ETH_Stop (rx_held cleared): not checked */
    if ((g_eth == NULL) || (ETH_RxGetCsum(g_eth, &r) != SPL_OK))
    {
        return LAN_RXCSUM_NONE;
    }
    return (r == ETH_RXCSUM_OK) ? LAN_RXCSUM_OK : ((r == ETH_RXCSUM_BAD) ? LAN_RXCSUM_BAD : LAN_RXCSUM_NONE);
}
