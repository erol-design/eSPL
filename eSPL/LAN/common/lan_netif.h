/* lwIP network interface glue over a family LAN port (lan_port.h), family independent: no SPL or device header is used here.
 * NO_SYS = 1: everything runs from the application's service loop, nothing in an interrupt. */
#ifndef LAN_NETIF_H
#define LAN_NETIF_H

#include <stdint.h>
#include "lwip/netif.h"

#ifdef __cplusplus
extern "C"
{
#endif

    typedef struct
    {
        uint32_t rx_ok;        /* frames accepted by lwIP (n->input returned ERR_OK) */
        uint32_t rx_err;       /* error frames and unusable-handle answers on receive */
        uint32_t rx_drop;      /* good frames dropped: no pbuf, or refused by n->input */
        uint32_t tx_ok;        /* frames queued on the MAC */
        uint32_t tx_err;       /* queue refused for another reason than a full ring (port not attached, MAC not running) */
        uint32_t tx_full;      /* queue refused: no free descriptor */
        uint32_t tx_hw;        /* Tx descriptors that finished with a hardware error */
        uint32_t tx_reclaimed; /* Tx descriptors returned (finished) */
        uint32_t len_last;     /* length of the last received frame */
        uint32_t rx_csum_hw;   /* frames whose checksums the MAC verified: lwIP software checks skipped (FINAL-001) */
        uint32_t rx_csum_bad;  /* frames the MAC marked with a checksum error: handed to lwIP with its checks on */
        uint32_t tx_zc;        /* frames queued without a copy (the pbuf itself, lan_port_tx_ref_ok) */
        uint32_t tx_stale;     /* zero-copy pbufs freed because the MAC dropped their frames (stop / re-init) */
        uint32_t rx_zc;        /* frames handed to lwIP in their own Rx buffer (no copy, lan_rx_zc_setup) */
        uint32_t rx_zc_empty;  /* frames copied because no spare buffer was free (lwIP still holds them all) */
    } LAN_Stats;

    extern LAN_Stats g_lan;

    /* lwIP assert / error record (arch/cc.h, LWIP-009). assert_*: the broken invariant that stopped the stack (the default
     * lan_lwip_assert does not return). error_*: refused calls / inputs counted by LWIP_ERROR (lwIP continues). */
    typedef struct
    {
        const char *assert_msg;
        const char *assert_file;
        uint32_t assert_line;
        uint32_t assert_count;
        const char *error_msg;
        const char *error_file;
        uint32_t error_line;
        uint32_t error_count;
    } LAN_LwipDiag;

    extern volatile LAN_LwipDiag g_lan_lwip_diag;

    /* Called by LWIP_ASSERT (arch/cc.h). Weak default: records the site in g_lan_lwip_diag and stops in a loop (a watchdog,
     * if the application runs one, then resets). An override must not return either: lwIP has no recovery path after a
     * failed assert. */
    void lan_lwip_assert(const char *msg, const char *file, int line);
    /* Called by LWIP_ERROR (arch/cc.h): counts and records the last site, returns (lwIP then refuses the call / input). */
    void lan_lwip_error(const char *msg, const char *file, int line);

    void lan_stats_clear(void);

    /* netif_add init callback: n->state must point to the 6 byte MAC address (copied into n->hwaddr). The netif starts as
     * the application leaves it: link state is the application's (netif_set_link_up / down from its link monitor). */
    err_t lan_netif_init(struct netif *n);

    /* Returns finished Tx descriptors, at most one ring per call (every status other than OK / HW ends the loop at once), and
     * frees the pbufs of zero-copy frames that finished. Zero-copy entries whose frames the MAC dropped (ETH_Stop, ETH_Init:
     * fewer frames in flight than queued entries) are freed too. */
    void lan_tx_reclaim(void);

    /* Zero-copy receive. Carves Rx buffers of buf_size bytes from mem (size bytes, 4-byte aligned, memory the DMA writes),
     * each preceded by LAN_RX_ZC_HDR bytes for lwIP's pbuf header (stride LAN_RX_ZC_HDR + buf_size): the first `ring`
     * buffers fill table[0 .. ring-1], the rest (at most LAN_RX_ZC_MAX) are spares. Call once, after lan_port_attach and
     * before the first ETH_Init, then initialise the driver with ETH_Config.rx_bufs = table, rx_count = ring, rx_buf_size =
     * buf_size (D-12). A received frame of at least LAN_RX_ZC_MIN bytes then reaches lwIP in its own buffer and a spare takes
     * its place in the ring; when lwIP frees the pbuf the buffer is a spare again. Shorter frames, or no spare free (lwIP
     * holds them all), or a port not running on this table: the frame is copied into a PBUF_POOL pbuf. mem and the table are
     * the LAN layer's / driver's from then on: the application never clears or refills them (ETH_Abort / ETH_Init keep the
     * table). Later calls change nothing. Returns the number of spares (0: refused, zero-copy receive off; the table is then
     * not written and the application initialises the driver without it). */
#define LAN_RX_ZC_HDR 32U
#define LAN_RX_ZC_STRIDE(buf_size) (LAN_RX_ZC_HDR + (buf_size))
    uint32_t lan_rx_zc_setup(uint8_t *mem, uint32_t size, uint8_t **table, uint32_t ring, uint32_t buf_size);

    /* Receives at most `budget` frames into lwIP (n->input). Returns 1 when the budget ran out (more frames may wait), else 0. */
    uint32_t lan_rx_service(struct netif *n, uint32_t budget);

#ifdef __cplusplus
}
#endif

#endif
