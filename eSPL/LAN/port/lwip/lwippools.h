/* lwIP custom pools (MEMP_USE_CUSTOM_POOLS), used only with LAN_MEM_POOLS = 1 (lwipopts.h): the pools behind mem_malloc
 * (MEM_USE_POOLS). Included several times by lwIP (memp_std.h X-macro): no include guard.
 *
 * Block sizes (struct pbuf 16 B + headers 54 B + payload, plus the 4 B pool helper):
 *  - 128 B: TCP header pbuf of a write without copy, ACK / control segments, ARP requests
 *  - 512 B: small copied writes and replies
 *  - 1600 B: a full copied TCP segment (16 + 54 + 1460 = 1530 B)
 * Counts (override with LAN_MEM_POOL_S_N / _M_N / _L_N): the large pool holds the TCP send buffer of copied writes plus four
 * (ADR-001: the heap had to hold TCP_SND_BUF + 4 kB), the small pool the send queue plus eight, the medium pool eight
 * queued small replies. STANDARD profile: 24 x 128, 8 x 512, 8 x 1600 B = about 20 kB (16 kB heap before).
 * Large count + 4 (was + 2, 2026-12-05, MBTCP-036): partly filled copied segments take a whole block each, so the
 * send buffer can span more blocks than TCP_SND_BUF / TCP_MSS, and the Ethernet DMA ring holds sent ones until its Tx
 * done. Modbus TCP server, 16 full segments of pipelined requests per round (F407): with + 2 the pool ran empty
 * (mem_err 171, tcp_write ERR_MEM, rounds up to 2.1 s, 1 500 requests/s); with + 4 none, 104 000 requests/s.
 * Medium count 8 (was 4, 2026-12-02): a Modbus TCP server queues 257-byte responses (331 B blocks); with 4 the fifth took
 * a 1600 B block (F407, 200 pipelined requests: 57 empty-pool events, 5 of 6 large blocks used), with 8 one event. An
 * empty pool is not a failure (the next bigger pool is taken), but the large blocks are the bulk TCP reserve. */
#if MEM_USE_POOLS

#ifndef LAN_MEM_POOL_S_N
#if LWIP_TCP
#define LAN_MEM_POOL_S_N (TCP_SND_QUEUELEN + 8)
#else
#define LAN_MEM_POOL_S_N 16
#endif
#endif
#ifndef LAN_MEM_POOL_M_N
#define LAN_MEM_POOL_M_N 8
#endif
#ifndef LAN_MEM_POOL_L_N
#if LWIP_TCP
#define LAN_MEM_POOL_L_N ((TCP_SND_BUF / TCP_MSS) + 4)
#else
#define LAN_MEM_POOL_L_N 4
#endif
#endif

LWIP_MALLOC_MEMPOOL_START
LWIP_MALLOC_MEMPOOL(LAN_MEM_POOL_S_N, 128)
LWIP_MALLOC_MEMPOOL(LAN_MEM_POOL_M_N, 512)
LWIP_MALLOC_MEMPOOL(LAN_MEM_POOL_L_N, 1600)
LWIP_MALLOC_MEMPOOL_END

#endif /* MEM_USE_POOLS */
