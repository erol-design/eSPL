/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Autometry (LICENSE at the repository root) */
/* Modbus TCP server (MBAP over lwIP raw TCP, NO_SYS), family independent: no SPL or device header.
 * Reference: MODBUS Messaging on TCP/IP Implementation Guide V1.0b (modbus.org, 2006-10-24), MBAP header section 3.1.3;
 * application layer in mb_pdu.h.
 *
 * Usage:
 *   1. lwIP is up (lwip_init, netif_add, link) with LWIP_TCP = 1 (eSPL/LAN lwipopts.h: LAN_LWIP_TCP = 1) and the TCP
 *      ISN secret drawn (lan_rand_init returned 0).
 *   2. The application keeps an MbTcp_Server object (static storage; the library holds pointers into it) and an Mb_Map
 *      that outlives the server, calls MbTcp_ServerInit once, then MbTcp_Start.
 *   3. Everything else runs from the application's lwIP service loop (lan_rx_service, sys_check_timeouts): the data
 *      callbacks of the map are called from there, never from an interrupt.
 *   4. MbTcp_Stop aborts every connection (RST) and closes the listener; the object can then be started again.
 *
 * Framing: a TCP stream may carry part of a request, several requests, or requests split anywhere. The server keeps the
 * unread bytes per connection and answers the requests in order. A protocol identifier other than 0 or an MBAP length
 * outside 2..254, or a function code 0x80..0xFF (an exception code, MBTCP-004), means the stream is not Modbus or lost
 * its framing. So does an MBAP length that disagrees with the length the request implies (Mb_PduLengthOk; MBTCP-009):
 * that request is answered with exception 0x03 first, since its MBAP header was valid. In every case the responses to
 * the requests before are still sent, the rest of the stream is discarded and the connection is closed with FIN
 * behind them (counted in framing_err); no attempt is made to resynchronise.
 *
 * Flow control: a request is only taken from the stream when the TCP send buffer can hold the largest response (260
 * bytes), so a write request is never executed without its response being queued. A response that lwIP refuses for
 * lack of memory (tcp_write ERR_MEM) is kept and retried, and the idle timeout does not run while one is pending; if it
 * cannot be queued within MBTCP_TX_TIMEOUT_S the connection is reset (RST, counted in tx_timeout), never closed with
 * FIN: the client must learn that the outcome of its last request is unknown. The same holds for queued responses
 * that make no progress for MBTCP_TX_TIMEOUT_S (no ACK: a client that stopped reading, no route; MBTCP-051). Unread bytes are not acknowledged to
 * the window (tcp_recved), so a client that pipelines faster than the server answers is slowed down by TCP itself.
 *
 * Unit identifier: MBTCP_UNIT_ANY answers every unit id. A configured id answers that id, 0xFF (the value the
 * implementation guide recommends for a directly addressed TCP device) and 0 (also accepted there; many clients send it
 * by default); other ids are consumed without a response (unit_drop), as a non-gateway device must not answer for
 * another unit.
 *
 * Memory: per connection MBTCP_ADU_MAX bytes of response buffer and MBTCP_RX_BUF bytes of receive buffer. Received
 * bytes are copied into the receive buffer and their pbuf freed at once; a connection holds at most two lwIP pbuf
 * chains (the rest of one segment that did not fit, and one segment lwIP keeps when the server refuses it while the
 * receive buffer is full, counted in rx_refused), however small the client's segments are.
 * Stack (arm-none-eabi-gcc 14.2, Cortex-M4, -Os / -O2, -fstack-usage): recv callback to the deepest mb_pdu.c handler
 * about 660 bytes (Conn_Recv 16-24, Conn_DrainBody 32-40, Mb_PduProcess 312, ReadRegs 288), plus the map callback of
 * the application and the lwIP input frames below it (about 160 bytes from lan_rx_service, README "Sizing"). */
#ifndef MBTCP_SERVER_H
#define MBTCP_SERVER_H

#include <stdint.h>
#include "mb_pdu.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define MBTCP_PORT_DEFAULT 502U
#define MBTCP_MBAP_LEN 7U                          /* transaction id, protocol id, length, unit id */
#define MBTCP_ADU_MAX (MBTCP_MBAP_LEN + MB_PDU_MAX) /* 260 */
#define MBTCP_UNIT_ANY 0x100U

/* connection slots per server object (compile-time; each costs about 300 bytes + MBTCP_RX_BUF + one lwIP TCP pcb) */
#ifndef MBTCP_MAX_CONN
#define MBTCP_MAX_CONN 4U
#endif
/* MBTCP-038: cfg.max_conn and the slot number in MbTcp_RequestInfo are uint8_t */
#if (MBTCP_MAX_CONN < 1) || (MBTCP_MAX_CONN > 255)
#error "mbtcp_server: MBTCP_MAX_CONN must be 1..255 (MBTCP-038)"
#endif

/* receive buffer per connection: at least one ADU; two let the next request arrive while one waits for send room */
#ifndef MBTCP_RX_BUF
#define MBTCP_RX_BUF (2U * MBTCP_ADU_MAX)
#endif
#if MBTCP_RX_BUF < MBTCP_ADU_MAX
#error "mbtcp_server: MBTCP_RX_BUF must hold one Modbus TCP request (260 bytes)"
#endif
/* MBTCP-038: rx_head and rx_len are uint16_t */
#if MBTCP_RX_BUF > 0xFFFFU
#error "mbtcp_server: MBTCP_RX_BUF must be at most 65535 bytes (MBTCP-038)"
#endif

/* a response refused by tcp_write (ERR_MEM) is retried for this many seconds, then the connection is reset; the same
 * limit applies to queued output that makes no progress (client not reading, no route; MBTCP-051) */
#ifndef MBTCP_TX_TIMEOUT_S
#define MBTCP_TX_TIMEOUT_S 10U
#endif
/* MBTCP-038: counted in the uint16_t tx_wait_s; 0 would reset a connection on the first refused tcp_write */
#if (MBTCP_TX_TIMEOUT_S < 1) || (MBTCP_TX_TIMEOUT_S > 0xFFFFU)
#error "mbtcp_server: MBTCP_TX_TIMEOUT_S must be 1..65535 (MBTCP-038)"
#endif

/* incomplete request (MBTCP-030): a connection whose next request has started but is not complete for this many
 * seconds is closed (RST, the request bytes stay unread), counted in adu_timeout. Range 1..65535: 0 is refused
 * (MBTCP-035), it would let a half request hold its slot and rx_buf for good when idle_timeout_s is 0. Counted per
 * lwIP poll (once per second) from the first one that sees the request incomplete, so the limit is reached between
 * N - 1 and N seconds after its first byte; bytes arriving meanwhile do not restart it. Independent of
 * idle_timeout_s (also with idle_timeout_s = 0), not counted while a response waits for tcp_write
 * (MBTCP_TX_TIMEOUT_S) or a complete request waits for send room (backpressure, idle_timeout_s). */
#ifndef MBTCP_ADU_TIMEOUT_S
#define MBTCP_ADU_TIMEOUT_S 5U
#endif
#if (MBTCP_ADU_TIMEOUT_S < 1) || (MBTCP_ADU_TIMEOUT_S > 0xFFFFU)
#error "mbtcp_server: MBTCP_ADU_TIMEOUT_S must be 1..65535 (0 is no longer off, MBTCP-035)"
#endif

/* per function code counters in MbTcp_Stats (MBTCP-019): 0 off (default), 1 on (2 x 4 x MBTCP_FC_SLOTS = 120 bytes
 * per server object). Slot of a function code: MbTcp_FcIndex. */
#ifndef MBTCP_FC_STATS
#define MBTCP_FC_STATS 0
#endif
#define MBTCP_FC_SLOTS 15U

    typedef enum
    {
        MBTCP_OK = 0,
        MBTCP_ERR_PARAM, /* NULL pointer, map NULL, unit_id > 0x100, max_conn > MBTCP_MAX_CONN, map->ident with a
                            NULL basic object or one longer than MB_DEVID_OBJECT_MAX (Mb_IdentValid), keepalive_s
                            != 0 without LWIP_TCP_KEEPALIVE (MBTCP-049) */
        MBTCP_ERR_STATE, /* MbTcp_ServerInit or MbTcp_Start on a running server, MbTcp_Stop from a map callback or
                            the accept_filter of the server */
        MBTCP_ERR_MEM,   /* no lwIP pcb for the listener (MEMP_NUM_TCP_PCB / MEMP_NUM_TCP_PCB_LISTEN) */
        MBTCP_ERR_BIND,  /* port already in use */
        MBTCP_ERR_LAYOUT, /* the caller was built with another MbTcp_Server layout than mbtcp_server.c: other
                            MBTCP_MAX_CONN / MBTCP_RX_BUF / MBTCP_FC_STATS or another sizeof (MBTCP-040) */
        MBTCP_ERR_COMPAT  /* MbTcp_CheckCompat: header and mbtcp_server.c binary differ (version, layout or size,
                            MBTCP-044) */
    } MbTcp_Status;

    typedef struct
    {
        uint16_t port;           /* 0: MBTCP_PORT_DEFAULT (502) */
        uint16_t unit_id;        /* 0..255, or MBTCP_UNIT_ANY */
        uint16_t idle_timeout_s; /* close a connection that completed no request for this long; 0: never. Counted
                                    from the last request taken from the stream, not from the last byte: a client
                                    that trickles a request (slow sender) or does not read its responses (requests
                                    wait for send room) is closed too, with RST when request bytes were left unread.
                                    Not counted while a response waits for tcp_write (MBTCP_TX_TIMEOUT_S). MBTCP-007 */
        uint16_t keepalive_s;    /* TCP keep-alive idle time (then 3 probes 2 s apart); 0: off.
                                    Needs LWIP_TCP_KEEPALIVE = 1: otherwise a value other than 0 makes
                                    MbTcp_Start return MBTCP_ERR_PARAM (MBTCP-049) */
        uint8_t max_conn;        /* 0: MBTCP_MAX_CONN; a further client is refused (RST) while all slots are in use */
        uint16_t evict_idle_s;   /* 0: off (default). Otherwise, all slots in use: the connection without a request
                                    for longest, at least this many seconds and with nothing pending, is closed (FIN)
                                    and the new client takes its slot; none such: refused as before (MBTCP-008) */
        const Mb_Map *map;       /* must stay valid while the server runs */
        /* optional, NULL: every client (MBTCP-016). Called for each new connection before it takes a slot, with the
         * client's IPv4 address (ip[0] first) and port; 0 refuses it (RST, counted in refused and filtered), any
         * other value lets it through. Modbus TCP has no authentication: an address list is a cheap layer next to
         * network separation, not a replacement. Runs in the lwIP context like the map callbacks; MbTcp_Stop from
         * inside is refused (MBTCP_ERR_STATE), MbTcp_CurrentRequest returns NULL there (MBTCP-026). */
        int (*accept_filter)(void *ctx, const uint8_t ip[4], uint16_t port);
        void *filter_ctx; /* first argument of accept_filter */
        /* optional (MBTCP-042), NULL: not measured. A free-running microsecond counter over all 32 bits (the RTU
         * slave's time base contract: a 1 MHz 32-bit timer, wrapping from 0xFFFFFFFF to 0), read before and after
         * every Mb_PduProcess call to keep MbTcp_Stats.cb_max_us. Runs in the lwIP context. */
        uint32_t (*clock_us)(void *ctx);
        void *clock_ctx; /* first argument of clock_us */
    } MbTcp_Config;

    typedef struct
    {
        uint32_t accepted;
        uint32_t refused;     /* connection attempts refused: no free slot, or accept_filter */
        uint32_t closed;      /* closed by the server (peer FIN, idle, framing, tx / ADU timeout, stop) */
        uint32_t errs;        /* lwIP error callbacks: reset by peer, retransmission timeout, keep-alive */
        uint32_t idle_closed; /* subset of closed: idle_timeout_s */
        uint32_t framing_err; /* subset of closed: bad protocol id, MBAP length (range or against the request) or
                                 function code 0x80..0xFF */
        uint32_t requests;    /* requests handed to Mb_PduProcess */
        uint32_t exceptions;  /* responses with the exception bit set */
        uint32_t unit_drop;   /* requests for another unit id, not answered */
        uint32_t backpress;   /* request postponed: TCP send buffer full */
        uint32_t tx_retry;    /* tcp_write ERR_MEM, response kept and sent later */
        uint32_t rx_refused;   /* segment refused (ERR_MEM): receive buffer full, lwIP keeps and retries it */
        uint32_t tx_timeout;   /* subset of closed: response not queued within MBTCP_TX_TIMEOUT_S, or queued output
                                  without an ACK for MBTCP_TX_TIMEOUT_S (MBTCP-051); connection reset */
        uint32_t filtered;     /* subset of refused: accept_filter returned 0 (MBTCP-016) */
        uint32_t evicted;      /* subset of closed: idle connection closed for a new client (evict_idle_s) */
        uint32_t adu_timeout;  /* subset of closed: request incomplete for MBTCP_ADU_TIMEOUT_S, reset (MBTCP-030) */
        /* MBTCP-042: longest Mb_PduProcess call in us (the map callbacks included), with cfg.clock_us; 0 without it.
         * The whole lwIP loop (every connection, the timers, the Ethernet receive ring) waits that long. */
        uint32_t cb_max_us;
        uint32_t accept_err; /* lwIP had no pcb for a new connection (pool empty); the client repeats its SYN, no RST
                                (MBTCP-050, 1.1.0) */
        uint32_t tx_out_err; /* tcp_output returned an error (ERR_MEM, ERR_RTE); lwIP retries, nothing lost (MBTCP-051,
                                1.1.0) */
#if MBTCP_FC_STATS
        /* [MbTcp_FcIndex(fc)]: requests (sum = requests) and exception responses (sum = exceptions) per function
         * code; the last slot counts every function code without a slot of its own, 0x80..0xFF included */
        uint32_t fc_requests[MBTCP_FC_SLOTS];
        uint32_t fc_exceptions[MBTCP_FC_SLOTS];
#endif
    } MbTcp_Stats;

    /* The request a map callback is running for (MBTCP-015), from MbTcp_CurrentRequest. */
    typedef struct
    {
        uint16_t transaction_id;
        uint8_t unit_id;      /* as received (0, 0xFF, or the configured / any id with MBTCP_UNIT_ANY) */
        uint8_t conn;         /* connection slot 0 .. MBTCP_MAX_CONN - 1, stable while the connection lasts */
        uint8_t remote_ip[4]; /* client IPv4 address, remote_ip[0] first (192.168.1.10 -> 192, 168, 1, 10) */
        uint16_t remote_port; /* client TCP port */
    } MbTcp_Request;

    struct MbTcp_Server;

    /* PRIVATE to mbtcp_server.c: one connection slot. The type is public only so that MbTcp_Server can be allocated
     * statically (sizeof); the application must not read or write its members (lwIP pcbs and pbufs live here). */
    typedef struct
    {
        struct MbTcp_Server *srv;
        struct tcp_pcb *pcb;
        struct pbuf *rx_over; /* rest of a received segment that did not fit into rx_buf */
        uint16_t rx_head;     /* first unread byte in rx_buf */
        uint16_t rx_len;      /* unread bytes in rx_buf (not yet acknowledged with tcp_recved, like rx_over) */
        uint16_t tx_len;      /* pending response in tx_buf, 0: none */
        uint16_t idle_s;
        uint16_t tx_wait_s; /* seconds the pending response has waited for tcp_write */
        uint16_t out_wait_s; /* polls that saw unsent output without a new ACK (MBTCP-051) */
        uint32_t out_ack;    /* pcb->lastack at the last poll that saw progress (MBTCP-051) */
        uint16_t adu_s;     /* polls that saw the next request incomplete (MBTCP_ADU_TIMEOUT_S) */
        uint8_t used;
        uint8_t peer_fin; /* client sent FIN: answer what is complete, then close */
        uint8_t close_after; /* framing lost (MBTCP-009): close once the pending response is queued */
        uint8_t tx_buf[MBTCP_ADU_MAX];
        uint8_t rx_buf[MBTCP_RX_BUF];
    } MbTcp_Conn;

    /* Owned by the application (static storage). Every member is PRIVATE to mbtcp_server.c (MBTCP-023): the
     * statistics are read with MbTcp_GetStats, the connection count with MbTcp_ConnCount. A full opaque type with a
     * storage union was considered and not done: it would hide sizeof from static allocation and add nothing the
     * rule does not. */
    typedef struct MbTcp_Server
    {
        MbTcp_Config cfg;
        struct tcp_pcb *listen;
        uint32_t running; /* 0 stopped, a fixed 32-bit mark while started (MBTCP-039: MbTcp_ServerInit tells a running
                             object from leftover storage) */
        uint8_t in_cb;   /* a map callback is running: the request below is valid */
        uint8_t cb_busy; /* any application callback is running (map, accept_filter): MbTcp_Stop refused (MBTCP-013,
                            MBTCP-026) */
        MbTcp_Request req; /* valid while in_cb (MbTcp_CurrentRequest) */
        MbTcp_Conn conn[MBTCP_MAX_CONN];
        MbTcp_Stats stats;
    } MbTcp_Server;

    /* Puts srv into the stopped state with zero statistics. Required once before the first MbTcp_Start unless the
     * object is in zero-initialised storage (a static object is; one on the stack or from a pool is not: MbTcp_Start
     * reads 'running' first and would act on whatever is there, MBTCP-022).
     * Returns MBTCP_OK; MBTCP_ERR_STATE (nothing changed) on a started server, also from inside its own callbacks
     * (MbTcp_Stop first: its pcbs would be lost and the callback's connection cleared under it, MBTCP-039);
     * MBTCP_ERR_PARAM for NULL. Leftover storage is refused only if it holds the 32-bit running mark, i.e. a server
     * object that was started and never stopped. MBTCP_ERR_LAYOUT: see below, nothing written. */
    MbTcp_Status MbTcp_ServerInitChk(MbTcp_Server *srv, uint32_t size, uint32_t sig);

    /* Opens the listener (IPv4, any local address) and starts accepting clients. The config is copied.
     * Precondition: srv is zero-initialised storage or went through MbTcp_ServerInit (MBTCP-022).
     * Returns MBTCP_OK; PARAM / STATE / MEM / BIND as listed in MbTcp_Status (nothing is left allocated on failure).
     * Restart: connections the server closed itself (idle timeout, peer FIN) stay in FIN_WAIT / TIME_WAIT on the port
     * for up to 2 x TCP_MSL (lwIP default 120 s). Without SO_REUSE = 1 in lwipopts.h, MbTcp_Start after MbTcp_Stop
     * returns MBTCP_ERR_BIND until they are gone (retry later); with SO_REUSE = 1 the listener and its connections use
     * SOF_REUSEADDR and the restart succeeds at once (a second server on the same port is still refused: BIND).
     * Caller: lwIP initialised, LWIP_TCP on, called from the lwIP context (not an interrupt). */
    MbTcp_Status MbTcp_StartChk(MbTcp_Server *srv, const MbTcp_Config *cfg, uint32_t size, uint32_t sig);

/* Layout check (MBTCP-040): MBTCP_MAX_CONN, MBTCP_RX_BUF and MBTCP_FC_STATS change the size and the member offsets of
 * MbTcp_Server. A unit built with other values than mbtcp_server.c would share one object with two layouts, which
 * neither the compiler nor the linker sees. MbTcp_ServerInit and MbTcp_Start therefore pass the caller's sizeof and
 * these three values; the library refuses a mismatch with MBTCP_ERR_LAYOUT before it touches the object. Set the
 * three macros in one configuration header (or the project's global defines) seen by every unit. An object refused
 * here must not be used with the other functions. */
#define MBTCP_LAYOUT_SIG                                                                                                  ((uint32_t)(MBTCP_MAX_CONN) | ((uint32_t)((MBTCP_FC_STATS) != 0) << 8) | ((uint32_t)(MBTCP_RX_BUF) << 16))
#define MbTcp_ServerInit(srv) MbTcp_ServerInitChk((srv), (uint32_t)sizeof(MbTcp_Server), MBTCP_LAYOUT_SIG)
#define MbTcp_Start(srv, cfg) MbTcp_StartChk((srv), (cfg), (uint32_t)sizeof(MbTcp_Server), MBTCP_LAYOUT_SIG)

    /* Aborts every connection (RST to the clients), closes the listener, keeps the statistics.
     * Returns MBTCP_OK (also for a stopped server: no effect), MBTCP_ERR_PARAM for NULL, MBTCP_ERR_STATE when called
     * from a map callback of this server: nothing is stopped then (MBTCP-013); stop it from the service loop after
     * the callback returned. Calling the lwIP service (lan_rx_service, sys_check_timeouts) from a callback is not
     * allowed either; that cannot be detected here. */
    MbTcp_Status MbTcp_Stop(MbTcp_Server *srv);

    /* Number of connections in use. */
    uint32_t MbTcp_ConnCount(const MbTcp_Server *srv);

    /* The request being processed, for a map callback of srv: unit id (several units behind one device, gateway
     * style), client address and connection slot (per-client write protection) (MBTCP-015). Only valid inside a map
     * callback of srv and until it returns; NULL anywhere else and for NULL. The callbacks get the map's ctx, not the
     * server: the application keeps its server object where its callbacks can reach it. */
    const MbTcp_Request *MbTcp_CurrentRequest(const MbTcp_Server *srv);

    /* Read-only view of the counters (MBTCP-023); valid as long as srv, updated in place by the server, kept across
     * MbTcp_Stop / MbTcp_Start, cleared by MbTcp_ServerInit. NULL for NULL. */
    const MbTcp_Stats *MbTcp_GetStats(const MbTcp_Server *srv);

    /* Slot of function code fc in MbTcp_Stats.fc_requests / fc_exceptions (MBTCP_FC_STATS 1): 0x01..0x06 -> 0..5,
     * 0x0F 6, 0x10 7, 0x14 8, 0x15 9, 0x16 10, 0x17 11, 0x18 12, 0x2B 13, any other MBTCP_FC_SLOTS - 1. Available
     * with any MBTCP_FC_STATS (a tool reading the counters over Modbus uses the same table). */
    uint8_t MbTcp_FcIndex(uint8_t fc);

    /* Compares the header the caller sees with the mbtcp_server.c binary: version (MB_VERSION of mb_pdu.h, one version
     * for the library), the layout signature MBTCP_LAYOUT_SIG and the size of MbTcp_Server and MbTcp_Config
     * (MBTCP-044). MbTcp_ServerInit / MbTcp_Start check the server layout on every call (MBTCP_ERR_LAYOUT); this adds
     * the version and the config struct, once at start-up. Not called directly: MBTCP_CHECK_COMPAT() passes the header
     * side. Returns MBTCP_OK or MBTCP_ERR_COMPAT (do not use the server then, report it visibly). */
    MbTcp_Status MbTcp_CheckCompat(uint32_t header_version, uint32_t sig, uint32_t server_size, uint32_t config_size);

/* once at start-up, next to MB_CHECK_COMPAT() */
#define MBTCP_CHECK_COMPAT()                                                                                           \
    MbTcp_CheckCompat(MB_VERSION, MBTCP_LAYOUT_SIG, (uint32_t)sizeof(MbTcp_Server), (uint32_t)sizeof(MbTcp_Config))

#ifdef __cplusplus
}
#endif

#endif /* MBTCP_SERVER_H */
