/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Autometry (LICENSE at the repository root) */
/* Modbus TCP client (MBAP over lwIP raw TCP, NO_SYS), family independent: no SPL or device header. Requests and
 * responses through mb_master.c; MBAP constants shared with mbtcp_server.h.
 * Reference: MODBUS Messaging on TCP/IP Implementation Guide V1.0b (modbus.org, 2006-10-24), sections 3.1.3 (MBAP) and
 * 4.2 (client: transaction identifier, response timeout).
 *
 * Usage:
 *   1. lwIP is up with LWIP_TCP = 1 and the TCP ISN secret drawn (as for the server). The application keeps an
 *      MbTcpC_Client object (static storage), calls MbTcpC_Init once, then MbTcpC_Connect(c, &cfg).
 *   2. MbTcpC_Submit(c, unit, &req) starts one transaction (also while the connection is still being set up: the
 *      request is sent once it is up). The result comes through cfg.done and MbTcpC_Result.
 *   3. MbTcpC_Poll(c) is called from the lwIP service loop (next to lan_rx_service / sys_check_timeouts): connect and
 *      response timeouts, a request waiting for send room. Every callback runs in that loop, never in an interrupt.
 *      Longest gap between two calls: MBTCPC_POLL_MAX_US (about 17.9 min; a longer gap can hide a timeout, MBSM-015).
 *   4. MbTcpC_Close closes the connection (FIN). A connection lost by the peer (FIN, RST, retransmission timeout) ends
 *      in the closed state with MbTcpC_ConnResult telling why; the client does NOT reconnect by itself (README
 *      "Master: errors stay visible"): the application calls MbTcpC_Connect again, with its own back-off.
 *
 * Transactions: one at a time per client object (no pipelining); every request gets the next transaction identifier.
 * A response is matched by transaction identifier and unit id: a response with an older identifier (the late answer
 * to a request that timed out) is discarded and counted (stale); one with the right identifier but another unit id,
 * or a PDU that does not fit the request (MbM_Parse), completes the transaction with MBM_ERR_RESPONSE. A protocol
 * identifier other than 0 or an MBAP length outside 2..254 means the stream lost its framing: the connection is reset
 * (RST, framing_err) and a waiting transaction ends with MBM_ERR_RESPONSE; no attempt is made to resynchronise (the
 * server's rule, MBTCP-009).
 * A response with the right identifier that is received at or after the response timeout ends the transaction with
 * MBM_ERR_TIMEOUT (counted in late, outputs untouched), whether or not MbTcpC_Poll saw the timeout first.
 * After MBM_ERR_TIMEOUT the connection stays open; the request may still be executed by the server (its answer will
 * be stale). After MBM_ERR_CONN a request that was sent may or may not have been executed.
 *
 * Flow control: a request is written only when the TCP send buffer can take it whole; otherwise it waits (counted in
 * tx_retry when tcp_write refused it for memory) and is retried from MbTcpC_Poll and the sent callback. A request not
 * written within the response timeout ends with MBM_ERR_TX: nothing of it reached the server, the connection stays.
 * The deadline is checked before every write attempt (MbTcpC_Poll and the sent callback alike), so send room that opens
 * at or after it does not put the request on the wire.
 *
 * Memory: MbTcpC_Client 972 bytes on Cortex-M with the default MBTCPC_RX_BUF (520), code about 2.1 KB (gcc -Os);
 * received bytes are copied out of every pbuf at once (no pbuf is kept, the slave's lesson MBTCP-001), and
 * acknowledged (tcp_recved) once consumed. Stack: recv callback 64 bytes + MbM_Parse, below 150 bytes, plus
 * cfg.done. */
#ifndef MBTCP_CLIENT_H
#define MBTCP_CLIENT_H

#include <stdint.h>
#include "mb_pdu.h"
#include "mb_master.h"
#include "mbtcp_server.h" /* MBTCP_PORT_DEFAULT, MBTCP_MBAP_LEN, MBTCP_ADU_MAX */

#ifdef __cplusplus
extern "C"
{
#endif

/* receive buffer: at least one ADU (MBTCP-038 style limits) */
#ifndef MBTCPC_RX_BUF
#define MBTCPC_RX_BUF (2U * MBTCP_ADU_MAX)
#endif
#if (MBTCPC_RX_BUF < MBTCP_ADU_MAX) || (MBTCPC_RX_BUF > 0xFFFFU)
#error "mbtcp_client: MBTCPC_RX_BUF must be 260..65535 bytes"
#endif

#define MBTCPC_CONNECT_TIMEOUT_DEFAULT_US 3000000UL
#define MBTCPC_RSP_TIMEOUT_DEFAULT_US 1000000UL
/* Largest connect / response timeout: 2^30 us (about 17.9 min). An elapsed time with bit 31 set reads as "not yet"
 * (a time taken in a callback may be newer than one read before it, MBRTU-008), so a timeout is seen only while the
 * elapsed time is in [limit, 2^31). This limit keeps that window at least 2^30 us wide for every allowed timeout
 * (MBSM-015; with 0x7FFFFFFF it was 1 us): MbTcpC_Poll must run at least once every MBTCPC_POLL_MAX_US while the
 * client is connecting or a transaction is open, which any service loop does. */
#define MBTCPC_TIME_MAX_US 0x40000000UL
#define MBTCPC_POLL_MAX_US (0x80000000UL - MBTCPC_TIME_MAX_US)

/* MbTcpC_State */
#define MBTCPC_CLOSED 0U
#define MBTCPC_CONNECTING 1U
#define MBTCPC_CONNECTED 2U

    typedef struct
    {
        uint8_t ip[4];                /* server IPv4 address, ip[0] first */
        uint16_t port;                /* 0: MBTCP_PORT_DEFAULT (502) */
        uint32_t connect_timeout_us;  /* 0: MBTCPC_CONNECT_TIMEOUT_DEFAULT_US */
        uint32_t response_timeout_us; /* from the accepted tcp_write; 0: MBTCPC_RSP_TIMEOUT_DEFAULT_US */
        uint16_t keepalive_s;         /* TCP keep-alive idle time; 0 off; non-zero without LWIP_TCP_KEEPALIVE: MbTcpC_Connect
                                         returns MBM_ERR_PARAM (MBSM-011) */
        /* required: free-running 32-bit microsecond counter (the RTU time base contract, wraps from 0xFFFFFFFF to 0).
         * Read inside the client's API calls and lwIP callbacks: it must only return the time. MbTcpC_Init,
         * MbTcpC_Connect, MbTcpC_Submit, MbTcpC_Poll and MbTcpC_Close are refused inside it (MBM_ERR_STATE / no
         * effect, MBSM-016). */
        uint32_t (*clock_us)(void *clock_ctx);
        void *clock_ctx;
        /* optional: once per transaction, from the lwIP service loop (MbTcpC_Poll, MbTcpC_Close, an lwIP callback,
         * or MbTcpC_Submit when the write fails at once and the connection is reset), with the request copy, result and
         * exception code (0 unless MBM_EXCEPTION). MbTcpC_Submit is allowed inside; MbTcpC_Init,
         * MbTcpC_Connect, MbTcpC_Close and MbTcpC_Poll are refused there (MBM_ERR_STATE / no effect). req points at the
         * client's copy: a MbTcpC_Submit inside done overwrites it, so read req before submitting the next request. */
        void (*done)(void *done_ctx, const MbM_Request *req, MbM_Result res, uint8_t exception);
        void *done_ctx;
    } MbTcpC_Config;

    typedef struct
    {
        uint32_t connects;     /* connections set up */
        uint32_t connect_fail; /* MBM_ERR_CONNECT: refused, timeout, no pcb */
        uint32_t conn_lost;    /* connections ended by the peer or an error (FIN, RST, retransmission, keep-alive) */
        uint32_t requests;     /* requests written */
        uint32_t responses;    /* MBM_OK + MBM_EXCEPTION */
        uint32_t exceptions;
        uint32_t timeouts;     /* MBM_ERR_TIMEOUT */
        uint32_t bad_response; /* MBM_ERR_RESPONSE */
        uint32_t framing_err;  /* connection reset: protocol id / MBAP length broken */
        uint32_t stale;        /* responses with an old transaction id (late answers), discarded */
        uint32_t late;         /* responses with the right id that came after the response timeout (MBM_ERR_TIMEOUT) */
        uint32_t tx_retry;     /* tcp_write ERR_MEM: request kept, retried */
        uint32_t tx_timeout;   /* MBM_ERR_TX: request not written within the response timeout */
        uint32_t aborted;      /* MBM_ERR_ABORTED / MBM_ERR_CONN / MBM_ERR_CONNECT endings of a transaction */
        uint32_t rsp_max_us;   /* longest time from the write to the accepted response */
    } MbTcpC_Stats;

    /* PRIVATE: the application must not touch the members. */
    typedef struct MbTcpC_Client
    {
        MbTcpC_Config cfg;
        struct tcp_pcb *pcb;
        struct tcp_pcb *cb_pcb; /* pcb of the lwIP callback running now (ERR_ABRT bookkeeping) */
        uint32_t open;          /* fixed mark while a pcb is owned (MbTcpC_Init refuses then) */
        uint32_t cb_busy;       /* fixed mark while cfg.done or cfg.clock_us runs (a pattern, not a flag: MbTcpC_Init
                                   on uninitialised storage, MBRTU-014) */
        uint8_t state;          /* MBTCPC_* */
        uint8_t txn;            /* 0 none, 1 waiting to be written, 2 waiting for the response */
        uint8_t unit;
        uint8_t last_ex;
        uint8_t abrt;           /* the pcb of cb_pcb was aborted inside its own callback */
        MbM_Result last;        /* result of the last completed transaction */
        MbM_Result conn_last;   /* why the last connection ended (MBM_OK: none ended yet / closed by MbTcpC_Close) */
        uint16_t tid;
        uint16_t tx_len;
        uint16_t rx_len;
        uint32_t t_conn_us;
        uint32_t t_txn_us;      /* submit time (waiting to be written) or write time (waiting for the response) */
        uint32_t conn_to_us;
        uint32_t rsp_to_us;
        MbM_Request req;
        uint8_t tx_buf[MBTCP_ADU_MAX];
        uint8_t rx_buf[MBTCPC_RX_BUF];
        MbTcpC_Stats stats;
    } MbTcpC_Client;

    /* Clears c (closed, counters zero). Required once unless c is zero-initialised static storage. MBM_ERR_STATE while
     * c owns a connection (close it first) or from cfg.done / cfg.clock_us; MBM_ERR_LAYOUT: caller built with another MBTCPC_RX_BUF /
     * sizeof (nothing written). */
    MbM_Result MbTcpC_InitChk(MbTcpC_Client *c, uint32_t size, uint32_t rx_buf);
#define MbTcpC_Init(c) MbTcpC_InitChk((c), (uint32_t)sizeof(MbTcpC_Client), (uint32_t)(MBTCPC_RX_BUF))

    /* Starts connecting with cfg (copied). MBM_OK: connecting (MbTcpC_State), the outcome shows in MbTcpC_State /
     * MbTcpC_ConnResult and in a waiting transaction. MBM_ERR_PARAM: NULL, clock_us NULL, a timeout over
     * MBTCPC_TIME_MAX_US, address 0.0.0.0. MBM_ERR_STATE: not closed, or from cfg.done / cfg.clock_us. MBM_ERR_CONNECT: no lwIP pcb or
     * tcp_connect refused at once (counted in connect_fail). Caller: lwIP context. */
    MbM_Result MbTcpC_Connect(MbTcpC_Client *c, const MbTcpC_Config *cfg);

    /* Starts a transaction to unit id 'unit' (0..255; 0 or 0xFF for a device addressed directly). MBM_OK, MBM_ERR_BUSY,
     * MBM_ERR_PARAM (MbM_Build refused it), MBM_ERR_STATE (closed, or from cfg.clock_us). */
    MbM_Result MbTcpC_Submit(MbTcpC_Client *c, uint8_t unit, const MbM_Request *req);

    /* Service loop: timeouts and a request waiting for send room. Returns 1 when a transaction completed in this call;
     * 0 and no effect from cfg.done / cfg.clock_us. */
    int MbTcpC_Poll(MbTcpC_Client *c);

    /* Closes the connection (FIN; a connection still being set up is dropped) and ends a running transaction with
     * MBM_ERR_ABORTED. MBM_OK (also when closed already), MBM_ERR_STATE from cfg.done / cfg.clock_us, MBM_ERR_PARAM for NULL. */
    MbM_Result MbTcpC_Close(MbTcpC_Client *c);

    uint8_t MbTcpC_State(const MbTcpC_Client *c);       /* MBTCPC_CLOSED / CONNECTING / CONNECTED */
    MbM_Result MbTcpC_ConnResult(const MbTcpC_Client *c); /* why the last connection ended, see conn_last */
    int MbTcpC_Busy(const MbTcpC_Client *c);
    MbM_Result MbTcpC_Result(const MbTcpC_Client *c, uint8_t *exception);
    const MbTcpC_Stats *MbTcpC_GetStats(const MbTcpC_Client *c);

    /* Header / binary check: version, MBTCPC_RX_BUF, sizeof MbTcpC_Client, MbTcpC_Config, MbM_Request. */
    MbM_Result MbTcpC_CheckCompat(uint32_t header_version, uint32_t rx_buf, uint32_t client_size, uint32_t config_size,
                                  uint32_t request_size);
#define MBTCPC_CHECK_COMPAT()                                                                                          \
    MbTcpC_CheckCompat(MB_VERSION, (uint32_t)(MBTCPC_RX_BUF), (uint32_t)sizeof(MbTcpC_Client),                          \
                       (uint32_t)sizeof(MbTcpC_Config), (uint32_t)sizeof(MbM_Request))

#ifdef __cplusplus
}
#endif

#endif /* MBTCP_CLIENT_H */
