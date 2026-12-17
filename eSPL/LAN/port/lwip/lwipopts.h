#ifndef LWIPOPTS_H
#define LWIPOPTS_H
/* lwIP 2.2.1 options for the eSPL H7 Ethernet test (NO_SYS, IPv4, ARP, ICMP, UDP; software checksums; no TCP). */
#define NO_SYS 1
/* Port contract (LWIP-012, eSPL issue #228): SYS_LIGHTWEIGHT_PROT 0 means SYS_ARCH_PROTECT is empty: memp, pbuf and mem are
 * NOT interrupt safe. Every lwIP call (pbuf_alloc / pbuf_free included) runs from the service loop only: lan_rx_service
 * and lan_tx_reclaim are called from the loop, never from the ETH interrupt. Moving any of them into an interrupt needs
 * SYS_LIGHTWEIGHT_PROT 1 and a sys_arch_protect / unprotect (PRIMASK) implementation first. */
#define SYS_LIGHTWEIGHT_PROT 0
#define LWIP_NETCONN 0
#define LWIP_SOCKET 0
/* TCP is off in the product build. A test image turns it on with the compiler define LAN_LWIP_TCP=1 (H753_HwTest, eSPL
 * issue #344); the TCP block further down then applies. */
#ifndef LAN_LWIP_TCP
#define LAN_LWIP_TCP 0
#endif
#define LWIP_TCP LAN_LWIP_TCP
#define LWIP_UDP 1
#define LWIP_ICMP 1
#define LWIP_ARP 1
#define LWIP_ETHERNET 1
#define LWIP_IPV4 1
#define LWIP_IPV6 0
/* Address policy (ETH-53): static address, no DHCP, no conflict detection (LWIP_ACD not built); see Net_LwipOnce in hwtest_eth.c. */
#define LWIP_DHCP 0
#define LWIP_DNS 0
#define LWIP_STATS 1 /* error counters (drops, memory / pool errors) are read by Net_StatsReport in hwtest_eth.c (ETH-66) */
#define LWIP_STATS_DISPLAY 0
/* IP fragmentation policy (ETH-44): both off, on purpose. The test uses the Ethernet MTU of 1500 (netif mtu in
 * hwtest_eth.c); the largest UDP datagram that is sent or accepted is 1472 bytes of payload (1500 - 20 IP - 8 UDP).
 * A fragmented datagram that arrives is dropped by ip4_input (IP_REASSEMBLY 0). With IP_FRAG 0 lwIP itself does NOT check
 * the MTU on output (LWIP-004, eSPL issue #220): a datagram longer than the MTU reaches the driver, and the only refusal is
 * the length check in lan_low_output (LAN/common/lan_netif.c: tot_len > lan_port_max_frame() -> ERR_MEM). That check is
 * mandatory in every port and must not be removed. Cost avoided: the reassembly buffers (IP_REASS_MAX_PBUFS
 * pbufs held for up to IP_REASS_MAXAGE seconds, taken from the 16-pbuf pool below) that a remote sender could use to starve
 * the receive path. A product that must accept fragments has to size that budget and re-enable both options. */
#define IP_REASSEMBLY 0
#define IP_FRAG 0
/* Asserts (LWIP-009, eSPL issue #225): LWIP_NOASSERT is NOT defined. lwIP asserts stay compiled in and go to
 * lan_lwip_assert (arch/cc.h, LAN/common/lan_netif.c: records the site, does not return); LWIP_ERROR refusals are counted
 * in g_lan_lwip_diag. With LWIP_NOASSERT the guards that exist only as asserts disappear and a misuse becomes silent memory
 * corruption. lwip/2.2.1-espl patch 0001 also turns the most important assert-only guards into real checks. */
/* ARP (LWIP-005, eSPL issue #221): static entries can be added for the known peers / gateway (etharp_add_static_entry,
 * after netif_add); they are never overwritten by received ARP. lwip/2.2.1-espl patch 0003 hardens etharp_input (sender
 * filter, no eviction from requests, no silent MAC change by overheard ARP). */
#define ETHARP_SUPPORT_STATIC_ENTRIES 1
/* TCP profiles (ADR-001, AIDP Master Campaign 2 IMP-005): compile-time choice per application with the compiler define
 * LAN_TCP_PROFILE (one of the values below). Window and send buffer in segments of TCP_MSS (1460 bytes):
 *   LAN_TCP_PROFILE_STANDARD  (0, default): receive window 4, send buffer 4, lwIP initial congestion window (RFC 3390,
 *                              4380 bytes). Unchanged eSPL/LAN behaviour.
 *   LAN_TCP_PROFILE_HIGH_RX   (1): window 16, send buffer 4. Faster peer -> device TCP; no static RAM cost for the window.
 *   LAN_TCP_PROFILE_STREAMING (2): window 16, send buffer 16, RFC 6928 initial window min(10 MSS, max(2 MSS, 14600))
 *                              through lwip/2.2.1-espl patch 0013 (ADR-002). Continuous device -> peer stream.
 * Measured on the NUCLEO-H753ZI, 400 MHz (H753_Bench, eSPL/H7/Docs/AIDP_MASTER_CAMPAIGN2.md section 10.8):
 *   peer -> device TCP 68..74 / 93..94 / 94..95 Mbps; device -> peer TCP ~92 Mbps in all three;
 *   8 MB/s acquisition stream: losses with STANDARD, 0 loss in 20 x 10 s with STREAMING;
 *   cost of the send buffer 16: about 1.3 kB more pools, the heap must hold the send buffer when the application copies
 *   into lwIP (checked below), and one service turn sends up to the whole window (software checksums, ~350 us at
 *   400 MHz; a control reply waits up to ~2 ms while the stream runs, ~0.5 ms with STANDARD).
 * Every other TCP setting below is the same in all profiles. */
#define LAN_TCP_PROFILE_STANDARD 0
#define LAN_TCP_PROFILE_HIGH_RX 1
#define LAN_TCP_PROFILE_STREAMING 2
#ifndef LAN_TCP_PROFILE
#define LAN_TCP_PROFILE LAN_TCP_PROFILE_STANDARD
#endif
#if (LAN_TCP_PROFILE != LAN_TCP_PROFILE_STANDARD) && (LAN_TCP_PROFILE != LAN_TCP_PROFILE_HIGH_RX) &&                           (LAN_TCP_PROFILE != LAN_TCP_PROFILE_STREAMING)
#error "LAN_TCP_PROFILE must be LAN_TCP_PROFILE_STANDARD, LAN_TCP_PROFILE_HIGH_RX or LAN_TCP_PROFILE_STREAMING"
#endif
/* TCP (LWIP-013, eSPL issue #229), applied only when a product turns LWIP_TCP on. lwip/2.2.1-espl patch 0005 fixes the
 * code findings; these settings close the configuration findings:
 *  - T6: the upstream ISN is predictable; the product must provide an RFC 6528 ISN (LWIP_HOOK_TCP_ISN, keyed hash + RNG).
 *  - T8: a listen backlog so a SYN flood cannot hold every pcb.
 *  - T9: the out-of-sequence queue is unbounded by default; it is limited per pcb. */
#if LWIP_TCP
/* T6: RFC 6528 ISN from LAN/common/lan_rand.c (SipHash-2-4 keyed with a 128-bit secret from the hardware RNG + a 4 us clock) */
#define LWIP_HOOK_FILENAME "lan_hooks.h"
#define LWIP_HOOK_TCP_ISN(local_ip, local_port, remote_ip, remote_port) lan_tcp_isn((local_ip), (local_port), (remote_ip), (remote_port))
#ifndef LWIP_HOOK_TCP_ISN
#error "LWIP_TCP needs LWIP_HOOK_TCP_ISN (RFC 6528 ISN, LWIP-013 T6)"
#endif
#define TCP_LISTEN_BACKLOG 1
#define TCP_DEFAULT_LISTEN_BACKLOG 2
#define TCP_OOSEQ_MAX_PBUFS 4
#define TCP_OOSEQ_MAX_BYTES (4 * TCP_MSS)
/* sizes for the H753_HwTest TCP services (echo 7, discard 9, chargen 19): 4 connections + listeners */
#define TCP_MSS 1460
#if LAN_TCP_PROFILE == LAN_TCP_PROFILE_STANDARD
#define LAN_TCP_WND_MSS 4
#define LAN_TCP_SND_MSS 4
#elif LAN_TCP_PROFILE == LAN_TCP_PROFILE_HIGH_RX
#define LAN_TCP_WND_MSS 16
#define LAN_TCP_SND_MSS 4
#else
#define LAN_TCP_WND_MSS 16
#define LAN_TCP_SND_MSS 16
/* ADR-002: RFC 6928 initial window, read by lwIP through patch 0013 (no application writes pcb->cwnd) */
#define LWIP_TCP_CALC_INITIAL_CWND(mss) ((tcpwnd_size_t)LWIP_MIN((10U * (mss)), LWIP_MAX((2U * (mss)), 14600U)))
#endif
#define TCP_WND (LAN_TCP_WND_MSS * TCP_MSS)
#define TCP_SND_BUF (LAN_TCP_SND_MSS * TCP_MSS)
#define TCP_SND_QUEUELEN (4 * TCP_SND_BUF / TCP_MSS)
/* segment and ROM / REF pbuf pools follow the send queue, never below the STANDARD values (32 / 16) */
#define MEMP_NUM_TCP_SEG ((TCP_SND_QUEUELEN > 32) ? TCP_SND_QUEUELEN : 32)
#define LAN_TCP_NUM_PBUF ((TCP_SND_QUEUELEN > 16) ? TCP_SND_QUEUELEN : 16)
#define MEMP_NUM_TCP_PCB 6
#define MEMP_NUM_TCP_PCB_LISTEN 4
#define LWIP_TCP_KEEPALIVE 1
#endif
/* Pool sizes and their reasons (CCL-2 ETH-38; numbers measured on the NUCLEO-H753ZI under 1472 B UDP echo + ping load, see
 * Docs/v0.12_ETH_CONTRACT.md):
 *  - PBUF_POOL_BUFSIZE 1536: one Rx pbuf holds a whole frame (ETH_FRAME_MAX 1514 <= 1536, same as the Rx buffer size).
 *  - PBUF_POOL_SIZE 16: twice the Rx ring (8 descriptors) and the per-turn receive budget (8 frames): the stack may keep
 *    as many frames as the ring holds and still have room to receive; measured peak 2, no pool error.
 *  - MEM_SIZE 16 kB: heap for Tx pbufs (ICMP / UDP replies, at most one frame each); measured peak 68 bytes. Generous on
 *    purpose, it can be cut down (no TCP, no reassembly).
 *  - MEMP_NUM_PBUF 16 (ROM / REF pbufs): measured peak 0.
 *  - MEMP_NUM_UDP_PCB is the lwIP default (4): the echo service uses one (measured 1).
 *  - ARP: with ARP_QUEUEING 0 every pending ARP entry may hold one queued pbuf (ARP_TABLE_SIZE 10): up to 10 of the 16
 *    pool pbufs for about 5 s (LWIP-005: replies to spoofed, unresolvable on-link sources). Patch 0003 keeps ARP requests
 *    from evicting entries; patch 0011 lets entries learned from requests and never used by us expire after 5 s and be
 *    recycled first. The pending-entry hold itself remains and is part of this pool budget.
 * Exhaustion is observable: lwIP statistics (LWIP_STATS 1) are printed by Net_StatsReport and the health monitor recovers a
 * receive path that stays without a pbuf. */
/* Timeouts (LWIP-010, eSPL issue #226): MEMP_NUM_SYS_TIMEOUT must hold the stack's own cyclic timers
 * (LWIP_NUM_SYS_TIMEOUT_INTERNAL: etharp_tmr here) plus every sys_timeout() the application keeps pending at the same
 * time. If the pool is empty, sys_timeout fails and a cyclic timer that re-arms itself is lost for good (etharp_tmr: ARP
 * entries no longer age, pending entries keep their queued pbufs). lwip/2.2.1-espl patch 0001 counts such a failure in
 * lwip_espl_sys_timeout_fail: non-zero means LAN_APP_SYS_TIMEOUTS is too small. The service loop of H753_HwTest uses no
 * sys_timeout of its own. */
#ifndef LAN_APP_SYS_TIMEOUTS
#define LAN_APP_SYS_TIMEOUTS 0
#endif
#define MEMP_NUM_SYS_TIMEOUT (LWIP_NUM_SYS_TIMEOUT_INTERNAL + LAN_APP_SYS_TIMEOUTS)
#define MEM_ALIGNMENT 4
/* Heap (ADR-001): 16 kB, STREAMING 32 kB (holds the 16-segment send buffer copied into lwIP plus replies; measured peak
 * in eSPL/H7/Docs/AIDP_MASTER_CAMPAIGN2.md section 10.9). An application may set LAN_MEM_SIZE (and place the heap with
 * LWIP_RAM_HEAP_POINTER). */
#ifndef LAN_MEM_SIZE
#if LWIP_TCP && (LAN_TCP_PROFILE == LAN_TCP_PROFILE_STREAMING)
#define LAN_MEM_SIZE (32 * 1024)
#else
#define LAN_MEM_SIZE (16 * 1024)
#endif
#endif
#define MEM_SIZE LAN_MEM_SIZE
#if LWIP_TCP
#define MEMP_NUM_PBUF LAN_TCP_NUM_PBUF
#if MEM_SIZE < (TCP_SND_BUF + 4096)
#error "MEM_SIZE must hold the TCP send buffer (copied writes) plus 4 kB for replies (ADR-001)"
#endif
#else
#define MEMP_NUM_PBUF 16
#endif
/* LAN_MEM_POOLS = 1 (opt-in, default 0): mem_malloc takes fixed-size blocks from three pools (lwippools.h) instead of the
 * first-fit heap: O(1) allocation and free for the TCP header / ACK pbufs and copied segments (F4 profile 2026-12-02:
 * mem_malloc / mem_free about 14 % of the lwIP time of TCP). The pools replace the heap (MEM_SIZE is then not allocated);
 * sizes and counts in lwippools.h. An allocation that finds its pool empty takes the next bigger one. A request larger
 * than the largest block (1600 B, about one copied full segment) is an lwIP assert, not NULL: an application that asks
 * for bigger PBUF_RAM pbufs (pbuf_clone of a receive chain, large copied buffers) must bound them (LAN/modbus did,
 * 2026-12-02). */
#ifndef LAN_MEM_POOLS
#define LAN_MEM_POOLS 0
#endif
#if LAN_MEM_POOLS
#define MEM_USE_POOLS 1
#define MEMP_USE_CUSTOM_POOLS 1
#define MEM_USE_POOLS_TRY_BIGGER_POOL 1
#endif
#define PBUF_POOL_SIZE 16
#define PBUF_POOL_BUFSIZE 1536
#define ETH_PAD_SIZE 0
/* Zero-copy receive (lan_rx_zc_setup): a received Rx buffer is handed to lwIP as a custom pbuf (pbuf_alloced_custom) */
#define LWIP_SUPPORT_CUSTOM_PBUF 1
#define LWIP_NETIF_LINK_CALLBACK 0
#define LWIP_NETIF_STATUS_CALLBACK 0
/* Checksums (AIDP Campaign 2 IMP-010): generated and checked in software by default; a port whose MAC inserts the transmit
 * checksums (lan_port_tx_csum_offload) turns generation off for its netif in lan_netif_init (per-netif control). */
#define LWIP_CHECKSUM_CTRL_PER_NETIF 1
#define CHECKSUM_GEN_IP 1
#define CHECKSUM_GEN_UDP 1
#define CHECKSUM_GEN_ICMP 1
#define CHECKSUM_CHECK_IP 1
#define CHECKSUM_CHECK_UDP 1
#define CHECKSUM_CHECK_ICMP 1
/* Software checksum routine: lwIP algorithm 3 (32-bit accumulation, inet_chksum.c) instead of the default 2 (16-bit).
 * Measured on F407_JZ_HwTest (STM32F407 168 MHz, Keil 5.41 AC6 -O1, 2026-12-01, tools/eth_bench.cs): 512-byte UDP echo
 * flood at the PC's maximum (21 400 datagrams/s) 9.8 % loss -> 0.00 %, echoed 78.9 -> 87.6 Mbit/s, longest service turn
 * 1300 -> 527 us; TCP both directions unchanged at line rate (91..94 Mbit/s). Every checksum is checked by the PC side
 * (UDP payload compare, TCP pattern / echo compare): no error. The H7 port was not re-measured with this setting. An
 * application may still choose another routine (LWIP_CHKSUM or LWIP_CHKSUM_ALGORITHM before this file). */
#ifndef LWIP_CHKSUM_ALGORITHM
#define LWIP_CHKSUM_ALGORITHM 3
#endif
#endif /* LWIPOPTS_H */
