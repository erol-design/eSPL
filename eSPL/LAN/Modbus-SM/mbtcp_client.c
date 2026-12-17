/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Autometry (LICENSE at the repository root) */
/* Modbus TCP client over lwIP raw TCP; behaviour and rules in mbtcp_client.h.
 *
 * Raw API rules (the server's, mbtcp_server.c): every callback runs from the lwIP service loop; recv p == NULL is the
 * peer's FIN; tcp_recved only for consumed bytes; requests are copied into lwIP (TCP_WRITE_FLAG_COPY); after tcp_err
 * the pcb is already freed; every callback is cleared before tcp_close / tcp_abort; a callback that aborted its own pcb
 * returns ERR_ABRT. */
#include <string.h>
#include "mbtcp_client.h"
#include "lwip/opt.h"

#if LWIP_TCP
#include "lwip/init.h"
#include "lwip/tcp.h"
#include "lwip/pbuf.h"

#if LWIP_VERSION_MAJOR < 2
#error "mbtcp_client: needs lwIP 2.x"
#endif
#if TCP_SND_BUF < MBTCP_ADU_MAX
#error "mbtcp_client: TCP_SND_BUF must hold one Modbus TCP request (260 bytes)"
#endif

#define CLI_OPEN 0x4D42544FUL /* "MBTO": MbTcpC_Client.open while a pcb is owned */
#define CB_BUSY 0x4D424344UL  /* "MBCD": MbTcpC_Client.cb_busy while cfg.done runs */
#define CB_CLOCK 0x4D42434BUL /* "MBCK": MbTcpC_Client.cb_busy while cfg.clock_us runs (MBSM-016) */

#define TXN_NONE 0U
#define TXN_PEND 1U
#define TXN_WAIT 2U

/* RATIONALE (MBSM-016): the clock is a callback as well. A MbTcpC_Close from inside it would free the pcb that the
 * code around the call (Try_Send, Rx_Process) still uses; the mark makes every changing API refuse while it runs. */
static uint32_t Now(MbTcpC_Client *c)
{
    uint32_t was = c->cb_busy; /* the clock is also read inside cfg.done (a Submit there) */
    uint32_t t;

    c->cb_busy = CB_CLOCK;
    t = c->cfg.clock_us(c->cfg.clock_ctx);
    c->cb_busy = was;
    return t;
}

/* 1 while cfg.done or cfg.clock_us runs: Init, Connect, Poll and Close are refused there */
static int In_Callback(const MbTcpC_Client *c)
{
    return ((c->cb_busy == CB_BUSY) || (c->cb_busy == CB_CLOCK)) ? 1 : 0;
}

/* MBRTU-008 seen on TCP: a time taken in a callback may be newer than one read before it; bit 31 = not yet */
static uint32_t Elapsed(uint32_t now_us, uint32_t t_us)
{
    uint32_t d = now_us - t_us;

    return ((d & 0x80000000UL) != 0U) ? 0U : d;
}

static void Pcb_Detach(struct tcp_pcb *pcb)
{
    tcp_arg(pcb, NULL);
    tcp_err(pcb, NULL);
    tcp_recv(pcb, NULL);
    tcp_sent(pcb, NULL);
    tcp_poll(pcb, NULL, 0U);
}

/* ends the transaction; cfg.done runs with cb_busy set */
static void Finish(MbTcpC_Client *c, MbM_Result res, uint8_t ex)
{
    c->txn = TXN_NONE;
    c->last = res;
    c->last_ex = ex;
    switch (res)
    {
    case MBM_OK:
        c->stats.responses++;
        break;
    case MBM_EXCEPTION:
        c->stats.responses++;
        c->stats.exceptions++;
        break;
    case MBM_ERR_TIMEOUT:
        c->stats.timeouts++;
        break;
    case MBM_ERR_RESPONSE:
        c->stats.bad_response++;
        break;
    case MBM_ERR_TX:
        c->stats.tx_timeout++;
        break;
    default:
        c->stats.aborted++;
        break;
    }
    if (c->cfg.done != NULL)
    {
        uint32_t was = c->cb_busy; /* cfg.done may nest once: Submit there, the write fails, the connection ends */

        c->cb_busy = CB_BUSY;
        c->cfg.done(c->cfg.done_ctx, &c->req, res, ex);
        c->cb_busy = was;
    }
}

/* the pcb is gone (already freed by lwIP, or closed / aborted by the caller): closed state, waiting transaction ended */
static void Conn_Gone(MbTcpC_Client *c, MbM_Result why)
{
    uint8_t was = c->state;

    c->pcb = NULL;
    c->open = 0U;
    c->state = MBTCPC_CLOSED;
    c->rx_len = 0U;
    c->conn_last = why;
    if (why == MBM_ERR_CONNECT)
    {
        c->stats.connect_fail++;
    }
    else if (why == MBM_ERR_CONN)
    {
        c->stats.conn_lost++;
    }
    else
    {
        /* closed by the application */
    }
    if (c->txn != TXN_NONE)
    {
        Finish(c, ((was == MBTCPC_CONNECTING) && (why != MBM_ERR_ABORTED)) ? MBM_ERR_CONNECT : why, 0U);
    }
}

/* RST; inside a callback of this pcb the callback must return ERR_ABRT (c->abrt) */
static void Conn_Kill(MbTcpC_Client *c, MbM_Result why)
{
    struct tcp_pcb *pcb = c->pcb;

    if (pcb == NULL)
    {
        return;
    }
    Pcb_Detach(pcb);
    if (pcb == c->cb_pcb)
    {
        c->abrt = 1U;
    }
    tcp_abort(pcb);
    Conn_Gone(c, why);
}

/* writes a waiting request when the send buffer takes it whole */
static void Try_Send(MbTcpC_Client *c)
{
    err_t e;

    if ((c->txn != TXN_PEND) || (c->state != MBTCPC_CONNECTED) || (c->pcb == NULL))
    {
        return;
    }
    if (Elapsed(Now(c), c->t_txn_us) >= c->rsp_to_us)
    {
        /* RATIONALE (MBSM-004): the write deadline is checked here, before the write, not only in MbTcpC_Poll after
         * it: send room that opens after the response timeout (in MbTcpC_Poll or the sent callback) must not put a
         * request on the wire that the caller already has to see as failed. Nothing was written: the connection stays
         * usable. Same comparison as the response timeout. */
        Finish(c, MBM_ERR_TX, 0U);
        return;
    }
    if ((tcp_sndbuf(c->pcb) < c->tx_len) || ((tcp_sndqueuelen(c->pcb) + 2U) > TCP_SND_QUEUELEN))
    {
        return; /* retried from the sent callback / MbTcpC_Poll */
    }
    e = tcp_write(c->pcb, c->tx_buf, c->tx_len, TCP_WRITE_FLAG_COPY);
    if (e == ERR_MEM)
    {
        c->stats.tx_retry++;
        return;
    }
    if (e != ERR_OK)
    {
        Conn_Kill(c, MBM_ERR_CONN);
        return;
    }
    (void)tcp_output(c->pcb); /* an error here leaves the data queued; lwIP retransmits it from its timers */
    c->stats.requests++;
    c->txn = TXN_WAIT;
    c->t_txn_us = Now(c);
}

static uint16_t Get16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

/* handles the complete ADUs at the start of rx_buf; returns the bytes consumed, or 0xFFFF after a framing error (the
 * connection is killed then) */
static uint32_t Rx_Process(MbTcpC_Client *c)
{
    uint32_t used = 0U;

    while ((c->rx_len - used) >= MBTCP_MBAP_LEN)
    {
        const uint8_t *a = &c->rx_buf[used];
        uint16_t len = Get16(&a[4]);
        uint16_t tid = Get16(&a[0]);

        if ((Get16(&a[2]) != 0U) || (len < 2U) || (len > (uint16_t)(MB_PDU_MAX + 1U)))
        {
            uint8_t waiting = (c->txn == TXN_WAIT) ? 1U : 0U;

            c->stats.framing_err++;
            if (waiting != 0U)
            {
                c->txn = TXN_NONE; /* reported below as MBM_ERR_RESPONSE, not by Conn_Kill as MBM_ERR_CONN */
            }
            Conn_Kill(c, MBM_ERR_CONN);
            if (waiting != 0U)
            {
                Finish(c, MBM_ERR_RESPONSE, 0U); /* closed already: a Submit from cfg.done gets MBM_ERR_STATE */
            }
            return 0xFFFFUL;
        }
        if ((c->rx_len - used) < (uint32_t)(6U + len))
        {
            break; /* rest of the ADU not received yet */
        }
        if ((c->txn == TXN_WAIT) && (tid == c->tid))
        {
            uint8_t ex = 0U;
            MbM_Result res = MBM_ERR_RESPONSE;
            uint32_t rt0 = Elapsed(Now(c), c->t_txn_us);

            if (rt0 >= c->rsp_to_us)
            {
                /* RATIONALE (MBSM-003, the RTU master's 'late' rule): the response timeout is the contract. Without
                 * this check the result of a response that came after it would depend on whether MbTcpC_Poll ran
                 * first (MBM_ERR_TIMEOUT) or the recv callback did (MBM_OK, outputs written). Same comparison as
                 * MbTcpC_Poll; MbM_Parse is not called, the outputs stay untouched. */
                c->stats.late++;
                res = MBM_ERR_TIMEOUT;
            }
            else if (a[6] == c->unit)
            {
                res = MbM_Parse(&c->req, &c->tx_buf[MBTCP_MBAP_LEN], (uint16_t)(c->tx_len - MBTCP_MBAP_LEN), &a[7],
                                (uint16_t)(len - 1U), &ex);
            }
            if ((res == MBM_OK) || (res == MBM_EXCEPTION))
            {
                uint32_t rt = Elapsed(Now(c), c->t_txn_us);

                if (rt > c->stats.rsp_max_us)
                {
                    c->stats.rsp_max_us = rt;
                }
            }
            used += (uint32_t)(6U + len);
            Finish(c, res, ex);
            if (c->pcb == NULL)
            {
                return 0xFFFFUL; /* cfg.done cannot close, but a Submit there may have killed the pcb */
            }
        }
        else
        {
            c->stats.stale++;
            used += (uint32_t)(6U + len);
        }
    }
    return used;
}

static err_t Cb_Recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    MbTcpC_Client *c = (MbTcpC_Client *)arg;
    uint16_t off = 0U;
    uint16_t total;

    LWIP_UNUSED_ARG(err);
    if (c == NULL)
    {
        if (p != NULL)
        {
            tcp_recved(pcb, p->tot_len);
            (void)pbuf_free(p); /* returns how many pbufs were freed, not an error code (MBSM-014) */
        }
        return ERR_OK;
    }
    c->cb_pcb = pcb;
    c->abrt = 0U;
    if (p == NULL)
    {
        /* peer FIN: the server closed; Modbus has nothing half-closed to finish */
        err_t e;

        Pcb_Detach(pcb);
        e = tcp_close(pcb);
        LWIP_ASSERT("mbtcp_client: tcp_close failed (lwIP 2.x returns ERR_OK)", e == ERR_OK);
        LWIP_UNUSED_ARG(e);
        Conn_Gone(c, MBM_ERR_CONN);
        c->cb_pcb = NULL;
        return ERR_OK;
    }
    total = p->tot_len;
    /* RATIONALE (MBTCP-001 lesson): the bytes are copied out and the pbuf freed at once, so a server that sends many
     * tiny segments cannot pile pbufs up in the client. After Rx_Process at most one incomplete ADU (< 260 bytes) is
     * left, so every pass copies at least one byte. */
    while (off < total)
    {
        uint16_t room = (uint16_t)(MBTCPC_RX_BUF - c->rx_len);
        uint16_t n = (uint16_t)(((uint16_t)(total - off) < room) ? (uint16_t)(total - off) : room);
        uint32_t used;
        u16_t got;

        /* RATIONALE (MBSM-014, as MBSM-009 for the server): off + n <= p->tot_len, so lwIP copies exactly n bytes (it
         * returns less only for a chain shorter than asked). The assert keeps a broken pbuf chain visible; nothing is
         * repaired here. */
        got = pbuf_copy_partial(p, &c->rx_buf[c->rx_len], n, off);
        LWIP_ASSERT("mbtcp_client: short pbuf copy (MBSM-014)", got == n);
        (void)got; /* LWIP_NOASSERT builds */
        off = (uint16_t)(off + n);
        c->rx_len = (uint16_t)(c->rx_len + n);
        used = Rx_Process(c);
        if (used == 0xFFFFUL)
        {
            break;
        }
        if (used != 0U)
        {
            c->rx_len = (uint16_t)(c->rx_len - used);
            (void)memmove(c->rx_buf, &c->rx_buf[used], c->rx_len);
        }
    }
    (void)pbuf_free(p); /* count of freed pbufs, not an error code */
    if (c->abrt != 0U)
    {
        c->cb_pcb = NULL;
        return ERR_ABRT;
    }
    if (c->pcb == pcb)
    {
        tcp_recved(pcb, total);
        Try_Send(c); /* a request submitted from cfg.done */
    }
    c->cb_pcb = NULL;
    return (c->abrt != 0U) ? ERR_ABRT : ERR_OK;
}

static err_t Cb_Sent(void *arg, struct tcp_pcb *pcb, u16_t len)
{
    MbTcpC_Client *c = (MbTcpC_Client *)arg;

    LWIP_UNUSED_ARG(len);
    if (c == NULL)
    {
        return ERR_OK;
    }
    c->cb_pcb = pcb;
    c->abrt = 0U;
    Try_Send(c);
    c->cb_pcb = NULL;
    return (c->abrt != 0U) ? ERR_ABRT : ERR_OK;
}

static void Cb_Err(void *arg, err_t err)
{
    MbTcpC_Client *c = (MbTcpC_Client *)arg;

    LWIP_UNUSED_ARG(err);
    if (c == NULL)
    {
        return;
    }
    /* the pcb is already freed by lwIP */
    Conn_Gone(c, (c->state == MBTCPC_CONNECTING) ? MBM_ERR_CONNECT : MBM_ERR_CONN);
}

static err_t Cb_Connected(void *arg, struct tcp_pcb *pcb, err_t err)
{
    MbTcpC_Client *c = (MbTcpC_Client *)arg;

    LWIP_UNUSED_ARG(err); /* always ERR_OK in lwIP 2.x; failures come through tcp_err */
    if (c == NULL)
    {
        return ERR_OK;
    }
    c->cb_pcb = pcb;
    c->abrt = 0U;
    c->state = MBTCPC_CONNECTED;
    c->stats.connects++;
    tcp_nagle_disable(pcb);
    if (c->txn == TXN_PEND)
    {
        c->t_txn_us = Now(c); /* the write timeout runs from the connection, not from the submit */
    }
#if LWIP_TCP_KEEPALIVE
    if (c->cfg.keepalive_s != 0U)
    {
        ip_set_option(pcb, SOF_KEEPALIVE);
        pcb->keep_idle = (u32_t)c->cfg.keepalive_s * 1000U;
        pcb->keep_intvl = 2000U;
        pcb->keep_cnt = 3U;
    }
#endif
    Try_Send(c);
    c->cb_pcb = NULL;
    return (c->abrt != 0U) ? ERR_ABRT : ERR_OK;
}

MbM_Result MbTcpC_InitChk(MbTcpC_Client *c, uint32_t size, uint32_t rx_buf)
{
    if (c == NULL)
    {
        return MBM_ERR_PARAM;
    }
    if ((size != (uint32_t)sizeof(MbTcpC_Client)) || (rx_buf != (uint32_t)MBTCPC_RX_BUF))
    {
        return MBM_ERR_LAYOUT;
    }
    if ((c->open == CLI_OPEN) || (In_Callback(c) != 0))
    {
        return MBM_ERR_STATE;
    }
    (void)memset(c, 0, sizeof(*c));
    return MBM_OK;
}

MbM_Result MbTcpC_Connect(MbTcpC_Client *c, const MbTcpC_Config *cfg)
{
    ip_addr_t a;
    struct tcp_pcb *pcb;
    err_t e;

    if ((c == NULL) || (cfg == NULL) || (cfg->clock_us == NULL) ||
        (cfg->connect_timeout_us > MBTCPC_TIME_MAX_US) || (cfg->response_timeout_us > MBTCPC_TIME_MAX_US) ||
        ((cfg->ip[0] | cfg->ip[1] | cfg->ip[2] | cfg->ip[3]) == 0U))
    {
        return MBM_ERR_PARAM;
    }
#if !LWIP_TCP_KEEPALIVE
    /* RATIONALE (MBSM-011, as MBTCP-049 for the server): without LWIP_TCP_KEEPALIVE the option cannot be set; a silently
     * ignored keepalive_s left the application believing a dead slave would be detected. Refused, nothing changed. */
    if (cfg->keepalive_s != 0U)
    {
        return MBM_ERR_PARAM;
    }
#endif
    if ((c->state != MBTCPC_CLOSED) || (In_Callback(c) != 0))
    {
        return MBM_ERR_STATE;
    }
    c->cfg = *cfg;
    c->conn_to_us = (cfg->connect_timeout_us != 0U) ? cfg->connect_timeout_us : MBTCPC_CONNECT_TIMEOUT_DEFAULT_US;
    c->rsp_to_us = (cfg->response_timeout_us != 0U) ? cfg->response_timeout_us : MBTCPC_RSP_TIMEOUT_DEFAULT_US;
    c->rx_len = 0U;
    pcb = tcp_new();
    if (pcb == NULL)
    {
        c->conn_last = MBM_ERR_CONNECT;
        c->stats.connect_fail++;
        return MBM_ERR_CONNECT;
    }
    tcp_arg(pcb, c);
    tcp_recv(pcb, Cb_Recv);
    tcp_sent(pcb, Cb_Sent);
    tcp_err(pcb, Cb_Err);
    IP_ADDR4(&a, cfg->ip[0], cfg->ip[1], cfg->ip[2], cfg->ip[3]);
    c->pcb = pcb;
    c->open = CLI_OPEN;
    c->state = MBTCPC_CONNECTING;
    c->t_conn_us = Now(c);
    e = tcp_connect(pcb, &a, (cfg->port != 0U) ? cfg->port : (u16_t)MBTCP_PORT_DEFAULT, Cb_Connected);
    if (e != ERR_OK)
    {
        /* RATIONALE: lwIP frees nothing on a failed tcp_connect (no route, ERR_MEM); the pcb is ours to drop */
        Pcb_Detach(pcb);
        tcp_abort(pcb);
        c->pcb = NULL;
        c->open = 0U;
        c->state = MBTCPC_CLOSED;
        c->conn_last = MBM_ERR_CONNECT;
        c->stats.connect_fail++;
        return MBM_ERR_CONNECT;
    }
    return MBM_OK;
}

MbM_Result MbTcpC_Submit(MbTcpC_Client *c, uint8_t unit, const MbM_Request *req)
{
    uint16_t n;

    if ((c == NULL) || (req == NULL))
    {
        return MBM_ERR_PARAM;
    }
    if ((c->state == MBTCPC_CLOSED) || (c->cb_busy == CB_CLOCK))
    {
        return MBM_ERR_STATE; /* inside cfg.clock_us (MBSM-016); inside cfg.done a Submit is allowed */
    }
    if (c->txn != TXN_NONE)
    {
        return MBM_ERR_BUSY;
    }
    n = MbM_Build(req, &c->tx_buf[MBTCP_MBAP_LEN]);
    if (n == 0U)
    {
        return MBM_ERR_PARAM;
    }
    c->tid = (uint16_t)(c->tid + 1U);
    c->tx_buf[0] = (uint8_t)(c->tid >> 8);
    c->tx_buf[1] = (uint8_t)(c->tid & 0xFFU);
    c->tx_buf[2] = 0U;
    c->tx_buf[3] = 0U;
    c->tx_buf[4] = (uint8_t)((n + 1U) >> 8);
    c->tx_buf[5] = (uint8_t)((n + 1U) & 0xFFU);
    c->tx_buf[6] = unit;
    c->tx_len = (uint16_t)(MBTCP_MBAP_LEN + n);
    c->unit = unit;
    c->req = *req;
    c->last_ex = 0U;
    c->txn = TXN_PEND;
    c->t_txn_us = Now(c);
    Try_Send(c);
    return MBM_OK;
}

int MbTcpC_Poll(MbTcpC_Client *c)
{
    uint32_t now;
    uint32_t done0;

    if ((c == NULL) || (In_Callback(c) != 0) || (c->state == MBTCPC_CLOSED))
    {
        return 0;
    }
    done0 = c->stats.responses + c->stats.timeouts + c->stats.bad_response + c->stats.tx_timeout + c->stats.aborted;
    now = Now(c);
    if (c->state == MBTCPC_CONNECTING)
    {
        if (Elapsed(now, c->t_conn_us) >= c->conn_to_us)
        {
            Conn_Kill(c, MBM_ERR_CONNECT);
        }
    }
    else
    {
        Try_Send(c); /* also ends a request not written within the response timeout (MBM_ERR_TX) */
        if ((c->txn == TXN_WAIT) && (Elapsed(Now(c), c->t_txn_us) >= c->rsp_to_us))
        {
            Finish(c, MBM_ERR_TIMEOUT, 0U); /* a late answer is discarded by its transaction id (stale) */
        }
        else
        {
            /* nothing due */
        }
    }
    return ((c->stats.responses + c->stats.timeouts + c->stats.bad_response + c->stats.tx_timeout +
             c->stats.aborted) != done0)
               ? 1
               : 0;
}

MbM_Result MbTcpC_Close(MbTcpC_Client *c)
{
    struct tcp_pcb *pcb;
    err_t e;

    if (c == NULL)
    {
        return MBM_ERR_PARAM;
    }
    if (In_Callback(c) != 0)
    {
        return MBM_ERR_STATE;
    }
    pcb = c->pcb;
    if (pcb == NULL)
    {
        return MBM_OK;
    }
    Pcb_Detach(pcb);
    e = tcp_close(pcb);
    if (e != ERR_OK)
    {
        /* SYN_SENT / connected pcbs close with ERR_OK in lwIP 2.x (ERR_MEM becomes a pending close); a safe end,
         * reached in the host test by injection (MBSM-017) */
        tcp_abort(pcb);
    }
    Conn_Gone(c, MBM_ERR_ABORTED);
    c->conn_last = MBM_OK;
    return MBM_OK;
}

uint8_t MbTcpC_State(const MbTcpC_Client *c)
{
    return (c == NULL) ? MBTCPC_CLOSED : c->state;
}

MbM_Result MbTcpC_ConnResult(const MbTcpC_Client *c)
{
    return (c == NULL) ? MBM_ERR_PARAM : c->conn_last;
}

int MbTcpC_Busy(const MbTcpC_Client *c)
{
    return ((c != NULL) && (c->txn != TXN_NONE)) ? 1 : 0;
}

MbM_Result MbTcpC_Result(const MbTcpC_Client *c, uint8_t *exception)
{
    if (c == NULL)
    {
        return MBM_ERR_PARAM;
    }
    if (exception != NULL)
    {
        *exception = c->last_ex;
    }
    return c->last;
}

const MbTcpC_Stats *MbTcpC_GetStats(const MbTcpC_Client *c)
{
    return (c == NULL) ? NULL : &c->stats;
}

MbM_Result MbTcpC_CheckCompat(uint32_t header_version, uint32_t rx_buf, uint32_t client_size, uint32_t config_size,
                              uint32_t request_size)
{
    if ((header_version != (uint32_t)MB_VERSION) || (rx_buf != (uint32_t)MBTCPC_RX_BUF) ||
        (client_size != (uint32_t)sizeof(MbTcpC_Client)) || (config_size != (uint32_t)sizeof(MbTcpC_Config)) ||
        (request_size != (uint32_t)sizeof(MbM_Request)))
    {
        return MBM_ERR_COMPAT;
    }
    return MBM_OK;
}

#endif /* LWIP_TCP */
