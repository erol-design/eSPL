/* LAN port for the STM32F407/417 Ethernet MAC: binds the family independent netif glue (LAN/common/lan_netif.c) to the
 * Autometry F4 ETH driver (resources/SPL/STM32F4_SPL/STM32F4xx_ETH_Autometry/Inc/stm32f4xx_eth.h). Every family port
 * provides this same header and function set (see port/stm32h7/lan_port.h).
 *
 * The port holds no DMA memory and no state of its own except the attach pointers: the application owns the ETH_Handle, the
 * rings and the Tx buffers (their placement in SRAM1 / SRAM2: the DMA cannot reach CCM RAM) and hands them over once with
 * lan_port_attach. PHY handling (reset, auto-negotiation, link) and the MAC start / stop stay with the application too.
 *
 * Checks: the F4 driver has no check levels (every check is a plain if); the port still keeps its own attached / running
 * checks so that its answers do not depend on the driver's error order. */
#ifndef LAN_PORT_H
#define LAN_PORT_H

#include <stdint.h>
#include "stm32f4xx_eth.h"

#ifdef __cplusplus
extern "C"
{
#endif

    typedef enum
    {
        LAN_PORT_OK = 0,   /* done (a frame was queued / reclaimed / received, the port was attached) */
        LAN_PORT_NONE,     /* nothing to do: no frame received, no Tx descriptor finished */
        LAN_PORT_FULL,     /* Tx: no free descriptor */
        LAN_PORT_HW,       /* the frame finished with a hardware error (still returned and, on Rx, to be released) */
        LAN_PORT_FATAL     /* not attached, MAC not running (stopped, aborted, never started) or a refused argument:
                              nothing was done, nothing to release */
    } LAN_PortStatus;

    /* tx_buffers: one Tx buffer per Tx descriptor, tx_stride bytes apart. Each buffer must hold a whole frame:
     * tx_stride >= ETH_FRAME_MAX. FATAL: h or tx_buffers NULL, or tx_stride < ETH_FRAME_MAX; the port is then left detached
     * (every later call answers FATAL / NONE / NULL / 0) until a successful attach. */
    LAN_PortStatus lan_port_attach(ETH_Handle *h, uint8_t *tx_buffers, uint32_t tx_stride);

    /* Longest frame the MAC accepts (destination + source + type + payload, without CRC). */
    uint32_t lan_port_max_frame(void);
    /* Number of Tx descriptors: the most one reclaim pass has to look at (0 when not attached). */
    uint32_t lan_port_tx_ring(void);
    /* The Tx buffer that the next lan_port_tx_submit queues (filled by the caller); NULL when not attached, the MAC is not
     * running or every descriptor is in use (that slot still holds the oldest queued frame). */
    uint8_t *lan_port_tx_slot(void);
    /* OK, FULL (no free descriptor), FATAL (not attached, MAC not running, refused by the driver). */
    LAN_PortStatus lan_port_tx_submit(uint8_t *buf, uint32_t len);
    /* Two-part frame from memory the caller keeps unchanged until reclaimed (zero-copy of a two-pbuf chain; both parts must
     * pass lan_port_tx_ref_ok). OK, FULL, FATAL as lan_port_tx_submit. */
    LAN_PortStatus lan_port_tx_submit2(uint8_t *buf, uint32_t len, uint8_t *buf2, uint32_t len2);
    /* Returns one finished Tx buffer to the caller: OK, HW (finished with an error, also returned), NONE (nothing finished,
     * not attached or MAC not running). */
    LAN_PortStatus lan_port_tx_reclaim(void);
    /* Cheap hints for the service loop (no state change): 1 when lan_port_rx_poll would return a frame / when
     * lan_port_tx_reclaim would return one. A port without such a query returns 1 (the full call then decides). */
    uint32_t lan_port_rx_ready(void);
    uint32_t lan_port_tx_done(void);
    /* Next received frame, no copy: OK / HW (release required), NONE (no frame), FATAL (not attached, MAC not running:
     * nothing held). */
    LAN_PortStatus lan_port_rx_poll(uint8_t **buf, uint32_t *len);
    /* Gives the frame of the last OK / HW poll back to the DMA; does nothing when no frame is held. */
    void lan_port_rx_release(void);
    /* 1 when the MAC inserts the IPv4 header and TCP / UDP / ICMP checksums of every queued frame (the handle was initialised
     * with ETH_OFFLOAD_TX_CSUM), else 0. */
    uint32_t lan_port_tx_csum_offload(void);
    /* 1: this port supports zero-copy Tx (lan_port_tx_ref_ok decides per frame); 0 when not attached. */
    uint32_t lan_port_tx_zero_copy(void);
    /* Zero-copy Tx: 1 when lan_port_tx_submit may queue this memory directly (the caller keeps it unchanged until the
     * descriptor is reclaimed): the frame lies inside SRAM1 / SRAM2 (0x2000_0000 .. 0x2002_0000), which the ETH DMA reads with
     * any alignment (RM0090 TDES2 "no limitation on the buffer address alignment"). CCM RAM, flash and other memory: 0, the
     * frame is copied into a Tx slot. 0 when not attached. */
    uint32_t lan_port_tx_ref_ok(const void *buf, uint32_t len);
    /* Frames queued and not yet reclaimed (driver tx_used); 0 when not attached. ETH_Stop / ETH_Init set it to 0. */
    uint32_t lan_port_tx_inflight(void);
    /* Zero-copy Rx: 1 when the handle was initialised with an Rx buffer table (ETH_Config.rx_bufs, D-12), so that
     * lan_port_rx_swap can hand a received buffer to the caller; else 0 (also when not attached). */
    uint32_t lan_port_rx_zero_copy(void);
    /* Size of one Rx buffer (ETH_Config.rx_buf_size); 0 when not attached or not initialised. */
    uint32_t lan_port_rx_buf_size(void);
    /* Zero-copy Rx: the buffer of the frame held since the last OK / HW lan_port_rx_poll becomes the caller's for good and
     * buf (lan_port_rx_buf_size bytes, 4-byte aligned, SRAM1 / SRAM2, owned by nobody else) takes its place in the ring at
     * the next lan_port_rx_release (ETH_RxSwap). OK, or FATAL (not attached, not running, no table, nothing held, already
     * swapped, buf unusable: nothing changed). */
    LAN_PortStatus lan_port_rx_swap(uint8_t *buf);
    /* Receive checksum verdict of the frame returned by the last OK lan_port_rx_poll (valid until lan_port_rx_release):
     * LAN_RXCSUM_OK = the MAC checked the IPv4 header and TCP / UDP / ICMP checksums and they are correct, LAN_RXCSUM_BAD = the
     * MAC found an error, LAN_RXCSUM_NONE = not checked (offload off, other frame types, nothing held). lan_rx_service skips
     * the lwIP software checks only for OK. */
#define LAN_RXCSUM_NONE 0U
#define LAN_RXCSUM_OK 1U
#define LAN_RXCSUM_BAD 2U
    uint32_t lan_port_rx_csum(void);

#ifdef __cplusplus
}
#endif

#endif
