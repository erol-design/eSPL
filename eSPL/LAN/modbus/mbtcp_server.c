/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Autometry (LICENSE at the repository root) */
/* Modbus TCP server over lwIP raw TCP; behaviour and rules in mbtcp_server.h.
 *
 * Raw API rules followed here (the same as the F407 / H753 HwTest TCP services, CCL-2 ETH_YIGIN): every callback runs from
 * the lwIP service loop; recv p == NULL is the peer's FIN; tcp_recved only for bytes that were consumed; responses are
 * copied into lwIP (TCP_WRITE_FLAG_COPY); after tcp_err the pcb is already freed and only the slot is released; every
 * callback is cleared before tcp_close; a callback that aborted its own pcb returns ERR_ABRT. */
#include <string.h>
#include "mbtcp_server.h"
#include "lwip/opt.h"

#if LWIP_TCP
#include "lwip/init.h"
#include "lwip/tcp.h"
#include "lwip/pbuf.h"

#if LWIP_VERSION_MAJOR < 2
#error "mbtcp_server: needs lwIP 2.x (tcp_close never fails on a connected pcb, Conn_TryClose)"
#endif

#if TCP_SND_BUF < MBTCP_ADU_MAX
#error "mbtcp_server: TCP_SND_BUF must hold one Modbus TCP response (260 bytes)"
#endif
#if TCP_SND_QUEUELEN < 4
#error "mbtcp_server: TCP_SND_QUEUELEN too small"
#endif

/* Optional cycle profiling (eSPL/LAN/common/lan_prof.h): with LAN_PROF = 1 and MBTCP_PROF_ID defined (a section id of
 * the application, >= LAN_PROF_APP) the request handling of every callback (framing, Mb_PduProcess, the map callbacks,
 * tcp_write / tcp_output of the response) is charged to that section; the LAN sections entered below it (lwIP output,
 * frame transmit) keep their own share. Otherwise nothing is compiled. */
#if defined(MBTCP_PROF_ID)
#include "lan_prof.h"
#define MBTCP_PROF_ENTER() LAN_PROF_ENTER(MBTCP_PROF_ID)
#define MBTCP_PROF_LEAVE() LAN_PROF_LEAVE()
#else
#define MBTCP_PROF_ENTER() ((void)0)
#define MBTCP_PROF_LEAVE() ((void)0)
#endif

#define MBTCP_POLL_INTERVAL 2U /* tcp_poll units of TCP_SLOW_INTERVAL (500 ms): once per second */
#define SRV_RUNNING 0x4D425453UL /* "MBTS": MbTcp_Server.running while started (MBTCP-039) */

static err_t Conn_Poll(void *arg, struct tcp_pcb *pcb);
static void Conn_Err(void *arg, err_t err);

/* unread stream bytes: rx_buf plus the kept rest of a segment (not yet acknowledged with tcp_recved) */
static u16_t Conn_Unread(const MbTcp_Conn *c)
{
    uint32_t n = c->rx_len;

    if (c->rx_over != NULL)
    {
        n += c->rx_over->tot_len;
    }
    return (u16_t)n; /* <= TCP_WND */
}

static void Conn_RxDrop(MbTcp_Conn *c)
{
    if (c->rx_over != NULL)
    {
        /* pbuf_free returns how many pbufs were freed, not an error code (MBTCP-047): nothing to check */
        (void)pbuf_free(c->rx_over);
        c->rx_over = NULL;
    }
    c->rx_head = 0U;
    c->rx_len = 0U;
}

/* free room at the end of rx_buf after moving the unread bytes to its start */
static uint16_t Conn_RxRoom(MbTcp_Conn *c)
{
    if (c->rx_head != 0U)
    {
        if (c->rx_len != 0U)
        {
            (void)memmove(c->rx_buf, &c->rx_buf[c->rx_head], c->rx_len);
        }
        c->rx_head = 0U;
    }
    return (uint16_t)(MBTCP_RX_BUF - c->rx_len);
}

/* copies the head of p into rx_buf; returns the rest (NULL when all of it fit), p's copied part is freed */
static struct pbuf *Conn_RxTake(MbTcp_Conn *c, struct pbuf *p)
{
    uint16_t room = Conn_RxRoom(c);
    uint16_t n = (p->tot_len < room) ? p->tot_len : room;

    if (n != 0U)
    {
        /* RATIONALE (MBTCP-047): n <= p->tot_len, so lwIP copies exactly n bytes (it returns less only for a chain
         * shorter than asked). The assert keeps a broken pbuf chain visible; nothing is repaired here. */
        u16_t got = pbuf_copy_partial(p, &c->rx_buf[c->rx_len], n, 0U);

        LWIP_ASSERT("mbtcp_server: short pbuf copy (MBTCP-047)", got == n);
        (void)got; /* LWIP_NOASSERT builds */
        c->rx_len = (uint16_t)(c->rx_len + n);
    }
    return pbuf_free_header(p, n);
}

static void Conn_Release(MbTcp_Conn *c)
{
    Conn_RxDrop(c);
    c->pcb = NULL;
    c->tx_len = 0U;
    c->idle_s = 0U;
    c->tx_wait_s = 0U;
    c->out_wait_s = 0U;
    c->out_ack = 0U;
    c->adu_s = 0U;
    c->used = 0U;
    c->peer_fin = 0U;
    c->close_after = 0U;
}

/* RATIONALE: after a successful tcp_close the pcb lives on (FIN_WAIT / LAST_ACK) and lwIP may still call its callbacks;
 * with the slot pointer left on it a late tcp_err would release the slot of a NEW connection placed there meanwhile. */
static void Pcb_Detach(struct tcp_pcb *pcb)
{
    tcp_arg(pcb, NULL);
    tcp_err(pcb, NULL);
    tcp_recv(pcb, NULL);
    tcp_sent(pcb, NULL);
    tcp_poll(pcb, NULL, 0U);
}

/* Graceful close; the slot is free on return. Unread request bytes: after the peer's FIN they are acknowledged first
 * (orderly FIN exchange); otherwise they stay unacknowledged and lwIP answers the close with RST (data was lost, the
 * client must know).
 * RATIONALE (MBTCP-012): on a connected pcb lwIP 2.x tcp_close cannot fail: a FIN that finds no segment memory sets
 * TF_CLOSEPEND, returns ERR_OK and is sent from tcp_fasttmr later (tcp.c, tcp_close_shutdown_fin); the RST case frees
 * the pcb and returns ERR_OK too. The former ERR_MEM retry from the poll callback was dead code and is gone. Any
 * other result would be a changed lwIP contract: asserted, not worked around (the pcb is already detached, lwIP's
 * default receive handler finishes it). Host test: Test_ClosePend. */
static void Conn_TryClose(MbTcp_Conn *c)
{
    struct tcp_pcb *pcb = c->pcb;
    err_t e;

    if ((c->peer_fin != 0U) && (Conn_Unread(c) != 0U))
    {
        tcp_recved(pcb, Conn_Unread(c));
    }
    Conn_RxDrop(c);
    Pcb_Detach(pcb);
    e = tcp_close(pcb);
    LWIP_ASSERT("mbtcp_server: tcp_close failed (lwIP 2.x returns ERR_OK, MBTCP-012)", e == ERR_OK);
    LWIP_UNUSED_ARG(e);
    c->srv->stats.closed++;
    Conn_Release(c);
}

/* RST; the caller is a callback of this pcb and must return ERR_ABRT */
static err_t Conn_Abort(MbTcp_Conn *c)
{
    struct tcp_pcb *pcb = c->pcb;

    Pcb_Detach(pcb);
    c->srv->stats.closed++;
    Conn_Release(c);
    tcp_abort(pcb);
    return ERR_ABRT;
}

/* RATIONALE (MBTCP-034, MBTCP-051): a push of what tcp_write already queued. On an error (ERR_MEM, ERR_RTE) the
 * segments stay on the unsent queue: lwIP calls tcp_output again after every poll callback (tcp_slowtmr, once per
 * second here) and on every incoming segment, so nothing is lost and there is nothing to undo here. The error is
 * counted (tx_out_err); output that makes no progress for MBTCP_TX_TIMEOUT_S ends in RST (Conn_Poll). */
static void Conn_Output(MbTcp_Conn *c)
{
    if (tcp_output(c->pcb) != ERR_OK)
    {
        c->srv->stats.tx_out_err++;
    }
}

/* room for the largest response: bytes and pbuf slots (a copied write of <= 260 bytes takes at most 2 queue entries) */
static int Conn_TxRoom(const MbTcp_Conn *c)
{
    return (tcp_sndbuf(c->pcb) >= MBTCP_ADU_MAX) && ((tcp_sndqueuelen(c->pcb) + 2U) <= TCP_SND_QUEUELEN);
}

/* 1: another complete request (or more received data) waits behind the current one */
static int Conn_MoreQueued(const MbTcp_Conn *c)
{
    uint16_t len;

    if (c->rx_over != NULL)
    {
        return 1;
    }
    if (c->rx_len < MBTCP_MBAP_LEN)
    {
        return 0;
    }
    len = (uint16_t)(((uint16_t)c->rx_buf[c->rx_head + 4U] << 8) | c->rx_buf[c->rx_head + 5U]);
    /* RATIONALE (MBTCP-046): len is not validated yet (any 0..0xFFFF); in 16 bits 6 + 0xFFFA.. wrapped to 0..5 and the
     * header alone counted as a complete request. Compared in 32 bits. */
    return ((uint32_t)c->rx_len >= (6UL + (uint32_t)len)) ? 1 : 0;
}

/* 1: nothing pending any more; 0: tcp_write ERR_MEM (kept, retried from sent / poll); -1: fatal write error */
static int Conn_Flush(MbTcp_Conn *c)
{
    err_t e;
    u8_t flags = TCP_WRITE_FLAG_COPY;

    if (c->tx_len == 0U)
    {
        return 1;
    }
    /* RATIONALE (MBTCP-036): with Nagle off (TF_NODELAY) lwIP gives a write without TCP_WRITE_FLAG_MORE a pbuf of
     * exactly its length (tcp_pbuf_prealloc), so every pipelined response took its own pbuf and TCP_SND_QUEUELEN (16)
     * was full after 14 of them: the server then waited for the client's ACK, with a delayed ACK about 45 ms every 14
     * responses (F407 board, 121 requests in one segment: 350 instead of several thousand requests/s). MORE while
     * another request waits makes lwIP allocate the segment with room behind it and copy the next responses into the
     * same pbuf; the last response of a pass goes without MORE (PSH set). */
    if (Conn_MoreQueued(c) != 0)
    {
        flags = (u8_t)(flags | TCP_WRITE_FLAG_MORE);
    }
    e = tcp_write(c->pcb, c->tx_buf, c->tx_len, flags);
    if (e == ERR_OK)
    {
        c->tx_len = 0U;
        c->tx_wait_s = 0U;
        return 1;
    }
    if (e == ERR_MEM)
    {
        c->srv->stats.tx_retry++;
        return 0;
    }
    return -1;
}

static int Unit_Accepted(const MbTcp_Server *s, uint8_t unit)
{
    /* 0xFF and 0 both address a TCP device directly (Implementation Guide V1.0b, unit identifier; MBTCP-002) */
    return (s->cfg.unit_id == MBTCP_UNIT_ANY) || (unit == s->cfg.unit_id) || (unit == 0xFFU) || (unit == 0U);
}

/* a request of 'total' bytes at the head of rx_buf is done: give its bytes back to the TCP window */
static void Conn_Consume(MbTcp_Conn *c, uint16_t total)
{
    c->rx_head = (uint16_t)(c->rx_head + total);
    c->rx_len = (uint16_t)(c->rx_len - total);
    if (c->rx_len == 0U)
    {
        c->rx_head = 0U;
    }
    tcp_recved(c->pcb, total);
    c->idle_s = 0U;
    c->adu_s = 0U; /* the next request starts its own MBTCP_ADU_TIMEOUT_S */
}

/* 1: the next request has started but is not complete (after Conn_DrainBody: a complete one only waits for send
 * room, rx_over is taken into rx_buf as long as rx_buf holds less than one ADU, so rx_buf alone decides) */
static int Conn_Partial(const MbTcp_Conn *c)
{
    const uint8_t *req = &c->rx_buf[c->rx_head];
    uint32_t total;

    if (c->rx_len == 0U)
    {
        return 0;
    }
    if (c->rx_len < MBTCP_MBAP_LEN)
    {
        return 1;
    }
    total = 6U + (((uint32_t)req[4] << 8) | req[5]); /* MBAP length already checked by Conn_DrainBody */
    return ((uint32_t)c->rx_len < total) ? 1 : 0;
}

/* RATIONALE (MBTCP-003): the requests before the bad frame were executed and their responses are queued (this pass or
 * earlier ones, maybe not yet acknowledged). RST would drop them; the rest of the stream is discarded instead
 * (acknowledged, so tcp_close does not turn into RST) and the connection closed with FIN behind the responses. */
static void Conn_FramingClose(MbTcp_Conn *c)
{
    c->srv->stats.framing_err++;
    tcp_recved(c->pcb, Conn_Unread(c));
    Conn_RxDrop(c);
    Conn_Output(c);
    Conn_TryClose(c);
}

/* fills the request context the map callbacks may read (MbTcp_CurrentRequest, MBTCP-015) */
static void Req_Info(MbTcp_Server *s, const MbTcp_Conn *c, const uint8_t *req)
{
    const ip4_addr_t *ip = ip_2_ip4(&c->pcb->remote_ip);

    s->req.transaction_id = (uint16_t)(((uint16_t)req[0] << 8) | req[1]);
    s->req.unit_id = req[6];
    s->req.conn = (uint8_t)(c - s->conn);
    s->req.remote_ip[0] = ip4_addr1(ip);
    s->req.remote_ip[1] = ip4_addr2(ip);
    s->req.remote_ip[2] = ip4_addr3(ip);
    s->req.remote_ip[3] = ip4_addr4(ip);
    s->req.remote_port = c->pcb->remote_port;
}

/* Answers every complete request in the stream as far as the send buffer allows, then closes after a peer FIN once
 * nothing is pending. Returns ERR_ABRT when the pcb was aborted (the calling callback must return it), else ERR_OK.
 * The slot may be released on return (c->used == 0). */
static err_t Conn_DrainBody(MbTcp_Conn *c)
{
    MbTcp_Server *s = c->srv;
    int wrote = 0;

    while (c->used != 0U)
    {
        const uint8_t *req;
        uint16_t len;
        uint16_t total;
        uint16_t n;
        int f = Conn_Flush(c);

        if (f < 0)
        {
            return Conn_Abort(c);
        }
        if (f == 0)
        {
            break;
        }
        if (c->close_after != 0U)
        {
            Conn_FramingClose(c); /* the 0x03 response of the bad request is queued (MBTCP-009) */
            return ERR_OK;
        }
        if ((c->rx_over != NULL) && (c->rx_len < MBTCP_ADU_MAX))
        {
            /* rx_buf then holds at least one ADU or everything that is unread */
            c->rx_over = Conn_RxTake(c, c->rx_over);
        }
        if (c->rx_len < MBTCP_MBAP_LEN)
        {
            break;
        }
        req = &c->rx_buf[c->rx_head];
        len = (uint16_t)(((uint16_t)req[4] << 8) | req[5]);
        /* length counts the unit id and the PDU: 1 + (1..253) */
        if ((req[2] != 0U) || (req[3] != 0U) || (len < 2U) || (len > (MB_PDU_MAX + 1U)))
        {
            Conn_FramingClose(c);
            return ERR_OK;
        }
        total = (uint16_t)(6U + len);
        if (c->rx_len < total)
        {
            break;
        }
        if (!Conn_TxRoom(c))
        {
            s->stats.backpress++;
            break;
        }
        if (!Unit_Accepted(s, req[6]))
        {
            s->stats.unit_drop++;
            Conn_Consume(c, total);
            continue;
        }
        s->stats.requests++;
#if MBTCP_FC_STATS
        s->stats.fc_requests[MbTcp_FcIndex(req[MBTCP_MBAP_LEN])]++;
#endif
        Req_Info(s, c, req);
        s->in_cb = 1U;
        s->cb_busy = 1U; /* the map callbacks run inside: MbTcp_Stop refused (MBTCP-013) */
        if (s->cfg.clock_us != NULL)
        {
            /* MBTCP-042: how long the map callbacks hold the lwIP loop */
            uint32_t t0 = s->cfg.clock_us(s->cfg.clock_ctx);
            uint32_t dt;

            n = Mb_PduProcess(s->cfg.map, &req[MBTCP_MBAP_LEN], (uint16_t)(len - 1U), &c->tx_buf[MBTCP_MBAP_LEN]);
            dt = (uint32_t)(s->cfg.clock_us(s->cfg.clock_ctx) - t0);
            if (dt > s->stats.cb_max_us)
            {
                s->stats.cb_max_us = dt;
            }
        }
        else
        {
            n = Mb_PduProcess(s->cfg.map, &req[MBTCP_MBAP_LEN], (uint16_t)(len - 1U), &c->tx_buf[MBTCP_MBAP_LEN]);
        }
        s->cb_busy = 0U;
        s->in_cb = 0U;
        if (n == 0U)
        {
            /* function code 0x80..0xFF (MBTCP-004): not a request, the peer is not a Modbus client */
            Conn_Consume(c, total);
            Conn_FramingClose(c);
            return ERR_OK;
        }
        if ((c->tx_buf[MBTCP_MBAP_LEN] & 0x80U) != 0U)
        {
            s->stats.exceptions++;
#if MBTCP_FC_STATS
            s->stats.fc_exceptions[MbTcp_FcIndex(req[MBTCP_MBAP_LEN])]++;
#endif
        }
        c->tx_buf[0] = req[0]; /* transaction id echoed */
        c->tx_buf[1] = req[1];
        c->tx_buf[2] = 0U;
        c->tx_buf[3] = 0U;
        c->tx_buf[4] = (uint8_t)((n + 1U) >> 8);
        c->tx_buf[5] = (uint8_t)((n + 1U) & 0xFFU);
        c->tx_buf[6] = req[6];
        c->tx_len = (uint16_t)(MBTCP_MBAP_LEN + n);
        wrote = 1; /* flushed at the top of the next pass */
        if (!Mb_PduLengthOk(&req[MBTCP_MBAP_LEN], (uint16_t)(len - 1U)))
        {
            /* RATIONALE (MBTCP-009): the MBAP length was in range but the request says otherwise; one of them is
             * wrong and the next request may start anywhere. TCP has no resynchronisation: the 0x03 response goes
             * out, then the connection closes (top of the next pass, after the flush). */
            c->close_after = 1U;
        }
        Conn_Consume(c, total); /* after Mb_PduProcess: req points into rx_buf */
    }
    if (c->used == 0U)
    {
        return ERR_OK;
    }
    if (wrote != 0)
    {
        Conn_Output(c);
    }
    if ((c->peer_fin != 0U) && (c->tx_len == 0U) && (c->rx_over == NULL) &&
        ((c->rx_len < MBTCP_MBAP_LEN) || Conn_TxRoom(c)))
    {
        /* every complete request is answered (an incomplete tail can never complete after FIN) */
        Conn_TryClose(c);
    }
    return ERR_OK;
}

/* Conn_DrainBody inside the optional profiling section */
static err_t Conn_Drain(MbTcp_Conn *c)
{
    err_t e;

    MBTCP_PROF_ENTER();
    e = Conn_DrainBody(c);
    MBTCP_PROF_LEAVE();
    return e;
}

static void Conn_Err(void *arg, err_t err)
{
    MbTcp_Conn *c = (MbTcp_Conn *)arg;

    (void)err;
    if (c != NULL)
    {
        c->srv->stats.errs++;
        c->pcb = NULL; /* already freed by lwIP: never touch it */
        Conn_Release(c);
    }
}

/* RATIONALE (MBTCP-001): received bytes are copied into the connection's rx_buf and the pbuf is freed at once. Holding
 * the pbufs instead let one client that sends tiny segments while the server waits for send room pin a pbuf per
 * segment (bounded by TCP_WND bytes, not by count): on the F4 port each is a PBUF_POOL buffer (16 of them), and the
 * whole device stopped receiving. Now a connection holds at most the rest of one segment (rx_over) plus the one
 * segment lwIP keeps when it is refused (ERR_MEM: lwIP retries it from tcp_fasttmr / the next input and drops further
 * data, which the client retransmits). */
static err_t Conn_Recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    MbTcp_Conn *c = (MbTcp_Conn *)arg;

    if (c == NULL)
    {
        /* RATIONALE (MBTCP-050): defensive, not reachable from the host test: every accepted pcb gets its slot as arg
         * and Pcb_Detach removes this callback together with the arg */
        if (p != NULL)
        {
            (void)pbuf_free(p); /* count of freed pbufs, not an error code (MBTCP-047) */
        }
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    if ((p == NULL) || (err != ERR_OK))
    {
        if (p != NULL)
        {
            (void)pbuf_free(p); /* count of freed pbufs, not an error code (MBTCP-047) */
        }
        c->peer_fin = 1U;
        return Conn_Drain(c);
    }
    if (c->rx_over != NULL)
    {
        c->rx_over = Conn_RxTake(c, c->rx_over);
        if (c->rx_over != NULL)
        {
            c->srv->stats.rx_refused++;
            return ERR_MEM; /* p stays with lwIP (refused_data), it is not touched here */
        }
    }
    c->rx_over = Conn_RxTake(c, p);
    return Conn_Drain(c);
}

static err_t Conn_Sent(void *arg, struct tcp_pcb *pcb, u16_t len)
{
    MbTcp_Conn *c = (MbTcp_Conn *)arg;

    (void)pcb;
    (void)len;
    if (c == NULL)
    {
        return ERR_OK;
    }
    return Conn_Drain(c);
}

static err_t Conn_Poll(void *arg, struct tcp_pcb *pcb)
{
    MbTcp_Conn *c = (MbTcp_Conn *)arg;

    if (c == NULL)
    {
        /* RATIONALE (MBTCP-050): defensive, not reachable from the host test (see Conn_Recv) */
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    /* RATIONALE (MBTCP-021): the pending response is retried before any timeout is looked at, and the idle timeout does
     * not close a connection that still owes a response: the request was executed, a quiet FIN would drop its answer
     * and a client repeating it could apply a non-idempotent write twice. A response that cannot be queued for
     * MBTCP_TX_TIMEOUT_S ends in RST, so the client learns that the outcome is unknown. */
    {
        err_t e = Conn_Drain(c);

        if (e != ERR_OK)
        {
            return e; /* ERR_ABRT: aborted inside */
        }
    }
    if (c->used == 0U)
    {
        return ERR_OK;
    }
    /* RATIONALE (MBTCP-051): MBTCP_TX_TIMEOUT_S covered only a response tcp_write refused. A queued response that never
     * leaves (client not reading: zero window; no route: ERR_RTE) waited without limit, lwIP's own persist limit is
     * minutes, and with idle_timeout_s 0 the slot and its rx_buf were never freed (Conn_Evict skips it: it is not
     * idle). Unsent data whose acknowledged sequence number has not moved for MBTCP_TX_TIMEOUT_S polls ends in RST, as a
     * response tcp_write refused: the client learns that the outcome is unknown. Any acknowledged byte restarts the
     * count, so a slow but reading client is not affected. */
    if ((c->pcb->unsent != NULL) && (c->pcb->lastack == c->out_ack))
    {
        c->out_wait_s++;
        if (c->out_wait_s >= MBTCP_TX_TIMEOUT_S)
        {
            c->srv->stats.tx_timeout++;
            return Conn_Abort(c);
        }
    }
    else
    {
        c->out_ack = c->pcb->lastack;
        c->out_wait_s = 0U;
    }
    if (c->tx_len != 0U)
    {
        c->tx_wait_s++;
        if (c->tx_wait_s >= MBTCP_TX_TIMEOUT_S)
        {
            c->srv->stats.tx_timeout++;
            return Conn_Abort(c);
        }
        return ERR_OK;
    }
    /* RATIONALE (MBTCP-030, MBTCP-035: always compiled, the limit cannot be 0): idle_timeout_s may be 0 (never) or
     * long; a client that sends part of a request and stops would then hold its slot and rx_buf for good, and a few
     * of them fill the server. The limit counts from the first poll that sees the request incomplete, not from its
     * last byte: a request trickled byte by byte ends too. Unread request bytes: the close becomes RST, the request
     * was never executed. */
    if (Conn_Partial(c) != 0)
    {
        c->adu_s++; /* back to 0 when the request completes (Conn_Consume) */
        if (c->adu_s >= MBTCP_ADU_TIMEOUT_S)
        {
            c->srv->stats.adu_timeout++;
            Conn_TryClose(c);
            return ERR_OK;
        }
    }
    if (c->idle_s < 0xFFFFU)
    {
        c->idle_s++;
    }
    if ((c->srv->cfg.idle_timeout_s != 0U) && (c->idle_s >= c->srv->cfg.idle_timeout_s))
    {
        c->srv->stats.idle_closed++;
        Conn_TryClose(c);
    }
    return ERR_OK;
}

static MbTcp_Conn *Slot_Free(MbTcp_Server *s)
{
    uint32_t i;

    for (i = 0U; i < s->cfg.max_conn; i++)
    {
        if (s->conn[i].used == 0U)
        {
            return &s->conn[i];
        }
    }
    return NULL;
}

/* RATIONALE (MBTCP-008): with every slot taken, a half-open connection (cable pulled, client gone) would keep its slot
 * until keep-alive or the idle timeout ends it. Opt-in (evict_idle_s): the connection without a request for longest,
 * at least evict_idle_s, is closed with FIN for the new client (Implementation Guide 4.2.1 suggests closing the oldest
 * unused one). Only a connection with nothing pending: no unread request bytes, no response waiting for tcp_write,
 * no peer FIN being finished; so no request is lost. Returns 1 when a slot was freed. */
static int Conn_Evict(MbTcp_Server *s)
{
    MbTcp_Conn *v = NULL;
    uint32_t i;

    for (i = 0U; i < s->cfg.max_conn; i++)
    {
        MbTcp_Conn *c = &s->conn[i];

        if ((c->used != 0U) && (c->pcb != NULL) && (c->rx_len == 0U) && (c->rx_over == NULL) && (c->tx_len == 0U) &&
            (c->peer_fin == 0U) && (c->idle_s >= s->cfg.evict_idle_s) && ((v == NULL) || (c->idle_s > v->idle_s)))
        {
            v = c;
        }
    }
    if (v == NULL)
    {
        return 0;
    }
    s->stats.evicted++;
    Conn_TryClose(v); /* nothing unread: FIN, the slot is free on return */
    return 1;
}

static err_t Srv_Accept(void *arg, struct tcp_pcb *pcb, err_t err)
{
    MbTcp_Server *s = (MbTcp_Server *)arg;
    MbTcp_Conn *c;

    if (s == NULL)
    {
        /* RATIONALE (MBTCP-050): defensive, not reachable from the host test: the listener always carries srv */
        return ERR_VAL;
    }
    if ((err != ERR_OK) || (pcb == NULL))
    {
        /* RATIONALE (MBTCP-050): lwIP had no pcb for the new connection (tcp_listen_input: pcb NULL, ERR_MEM). No RST
         * goes out; the client repeats its SYN and is accepted once a pcb is free. Counted, nothing else to do. */
        s->stats.accept_err++;
        return ERR_VAL;
    }
    if (s->cfg.accept_filter != NULL)
    {
        const ip4_addr_t *ip = ip_2_ip4(&pcb->remote_ip);
        uint8_t a[4];

        a[0] = ip4_addr1(ip);
        a[1] = ip4_addr2(ip);
        a[2] = ip4_addr3(ip);
        a[3] = ip4_addr4(ip);
        int pass;

        /* RATIONALE (MBTCP-026): a MbTcp_Stop from inside would close the listener and then this function would still
         * put the new pcb into a slot of a stopped server; refused like from a map callback. in_cb stays 0: there is
         * no request (MbTcp_CurrentRequest NULL). */
        s->cb_busy = 1U;
        pass = s->cfg.accept_filter(s->cfg.filter_ctx, a, pcb->remote_port);
        s->cb_busy = 0U;
        if (pass == 0)
        {
            s->stats.refused++;
            s->stats.filtered++;
            return ERR_MEM; /* as for a full server: lwIP aborts the new pcb (RST), MBTCP-016 */
        }
    }
    c = Slot_Free(s);
    if ((c == NULL) && (s->cfg.evict_idle_s != 0U) && Conn_Evict(s))
    {
        c = Slot_Free(s);
    }
    if (c != NULL)
    {
        Conn_Release(c);
        c->used = 1U;
        c->srv = s;
        c->pcb = pcb;
        tcp_arg(pcb, c);
        tcp_err(pcb, Conn_Err);
        tcp_recv(pcb, Conn_Recv);
        tcp_sent(pcb, Conn_Sent);
        tcp_poll(pcb, Conn_Poll, MBTCP_POLL_INTERVAL);
        tcp_nagle_disable(pcb); /* request / response: a response must not wait for the ACK of the previous one */
#if LWIP_TCP_KEEPALIVE
        if (s->cfg.keepalive_s != 0U)
        {
            ip_set_option(pcb, SOF_KEEPALIVE);
            pcb->keep_idle = (u32_t)s->cfg.keepalive_s * 1000U;
            pcb->keep_intvl = 2000UL;
            pcb->keep_cnt = 3U;
        }
#endif
        s->stats.accepted++;
        return ERR_OK;
    }
    s->stats.refused++;
    return ERR_MEM; /* lwIP aborts the new pcb (RST): it must not be used after this return */
}

/* RATIONALE (MBTCP-039): the clear is refused while the object is started: its pcbs carry srv as their argument and
 * a callback's Conn_DrainBody keeps using its slot after the callback returns. 'running' holds a 32-bit mark instead
 * of 1 so that leftover stack or pool storage (the case MbTcp_ServerInit exists for) is almost never mistaken for a
 * started server. */
/* cfg.max_conn limit; with MBTCP_MAX_CONN 255 every uint8_t value is valid and the comparison would be constant
 * (gcc -Wtype-limits, MBTCP-038 range end) */
static int MaxConn_Ok(uint8_t n)
{
#if MBTCP_MAX_CONN < 255
    return (n <= MBTCP_MAX_CONN) ? 1 : 0;
#else
    (void)n;
    return 1;
#endif
}

/* RATIONALE (MBTCP-040): the caller's sizeof and configuration word are compared before anything is written; with
 * another layout even the memset would cover the wrong size. */
static int Layout_Ok(uint32_t size, uint32_t sig)
{
    return ((size == (uint32_t)sizeof(MbTcp_Server)) && (sig == MBTCP_LAYOUT_SIG)) ? 1 : 0;
}

MbTcp_Status MbTcp_ServerInitChk(MbTcp_Server *srv, uint32_t size, uint32_t sig)
{
    if (srv == NULL)
    {
        return MBTCP_ERR_PARAM;
    }
    if (Layout_Ok(size, sig) == 0)
    {
        return MBTCP_ERR_LAYOUT;
    }
    if (srv->running == SRV_RUNNING)
    {
        return MBTCP_ERR_STATE;
    }
    (void)memset(srv, 0, sizeof(*srv));
    return MBTCP_OK;
}

MbTcp_Status MbTcp_StartChk(MbTcp_Server *srv, const MbTcp_Config *cfg, uint32_t size, uint32_t sig)
{
    struct tcp_pcb *pcb;
    struct tcp_pcb *l;
    uint32_t i;
    err_t e;

    if ((srv == NULL) || (cfg == NULL) || (cfg->map == NULL) || (cfg->unit_id > MBTCP_UNIT_ANY) ||
        (MaxConn_Ok(cfg->max_conn) == 0))
    {
        return MBTCP_ERR_PARAM;
    }
    if (Mb_IdentValid(cfg->map->ident) == 0)
    {
        return MBTCP_ERR_PARAM; /* basic object missing (MBTCP-006) or an object too long (MBTCP-027) */
    }
#if !LWIP_TCP_KEEPALIVE
    /* RATIONALE (MBTCP-049): without LWIP_TCP_KEEPALIVE the option cannot work; accepting it would let the
     * application believe a pulled cable is detected. Refused, nothing changed. */
    if (cfg->keepalive_s != 0U)
    {
        return MBTCP_ERR_PARAM;
    }
#endif
    if (Layout_Ok(size, sig) == 0)
    {
        return MBTCP_ERR_LAYOUT;
    }
    if (srv->running != 0U)
    {
        return MBTCP_ERR_STATE;
    }
    srv->cfg = *cfg;
    if (srv->cfg.port == 0U)
    {
        srv->cfg.port = MBTCP_PORT_DEFAULT;
    }
    if (srv->cfg.max_conn == 0U)
    {
        srv->cfg.max_conn = (uint8_t)MBTCP_MAX_CONN;
    }
    for (i = 0U; i < MBTCP_MAX_CONN; i++)
    {
        srv->conn[i].rx_over = NULL;
        Conn_Release(&srv->conn[i]);
        srv->conn[i].srv = srv;
    }
    pcb = tcp_new_ip_type(IPADDR_TYPE_V4);
    if (pcb == NULL)
    {
        return MBTCP_ERR_MEM;
    }
#if SO_REUSE
    /* accepted pcbs inherit the option: a restart does not wait for the old connections' TIME_WAIT (mbtcp_server.h) */
    ip_set_option(pcb, SOF_REUSEADDR);
#endif
    e = tcp_bind(pcb, IP4_ADDR_ANY, srv->cfg.port);
    if (e != ERR_OK)
    {
        /* RATIONALE (MBTCP-034): the pcb is still CLOSED (never listened, never connected): lwIP 2.2.1 tcp_close
         * frees it and returns ERR_OK in that state (tcp_close_shutdown, case CLOSED); no FIN, no ERR_MEM */
        (void)tcp_close(pcb);
        return (e == ERR_USE) ? MBTCP_ERR_BIND : MBTCP_ERR_MEM;
    }
    /* SO_REUSE: tcp_listen itself refuses a second listener on the port (ERR_USE) */
    l = tcp_listen_with_backlog_and_err(pcb, TCP_DEFAULT_LISTEN_BACKLOG, &e);
    if (l == NULL)
    {
        (void)tcp_close(pcb); /* on failure the original pcb is still ours */
        return (e == ERR_USE) ? MBTCP_ERR_BIND : MBTCP_ERR_MEM;
    }
    tcp_arg(l, srv);
    tcp_accept(l, Srv_Accept);
    srv->listen = l;
    srv->running = SRV_RUNNING;
    return MBTCP_OK;
}

/* RATIONALE (MBTCP-013): a map callback runs inside Conn_DrainBody, which keeps using its connection after
 * Mb_PduProcess returns; a Stop from there would release that slot and abort its pcb under the loop (use after free).
 * Refused with STATE instead of deferred: the caller sees it did not happen. */
MbTcp_Status MbTcp_Stop(MbTcp_Server *srv)
{
    uint32_t i;

    if (srv == NULL)
    {
        return MBTCP_ERR_PARAM;
    }
    if (srv->cb_busy != 0U)
    {
        return MBTCP_ERR_STATE;
    }
    if (srv->running != SRV_RUNNING)
    {
        return MBTCP_OK;
    }
    for (i = 0U; i < MBTCP_MAX_CONN; i++)
    {
        MbTcp_Conn *c = &srv->conn[i];

        if ((c->used != 0U) && (c->pcb != NULL))
        {
            struct tcp_pcb *pcb = c->pcb;

            Pcb_Detach(pcb);
            srv->stats.closed++;
            Conn_Release(c);
            tcp_abort(pcb);
        }
    }
    tcp_arg(srv->listen, NULL);
    tcp_accept(srv->listen, NULL);
    (void)tcp_close(srv->listen); /* a listening pcb closes immediately (ERR_OK) */
    srv->listen = NULL;
    srv->running = 0U;
    return MBTCP_OK;
}

const MbTcp_Request *MbTcp_CurrentRequest(const MbTcp_Server *srv)
{
    return ((srv != NULL) && (srv->in_cb != 0U)) ? &srv->req : NULL;
}

uint8_t MbTcp_FcIndex(uint8_t fc)
{
    static const uint8_t k_fc[MBTCP_FC_SLOTS - 1U] = {0x01U, 0x02U, 0x03U, 0x04U, 0x05U, 0x06U, 0x0FU,
                                                      0x10U, 0x14U, 0x15U, 0x16U, 0x17U, 0x18U, 0x2BU};
    uint8_t i;

    for (i = 0U; i < (uint8_t)(MBTCP_FC_SLOTS - 1U); i++)
    {
        if (k_fc[i] == fc)
        {
            return i;
        }
    }
    return (uint8_t)(MBTCP_FC_SLOTS - 1U);
}

const MbTcp_Stats *MbTcp_GetStats(const MbTcp_Server *srv)
{
    return (srv != NULL) ? &srv->stats : NULL;
}

uint32_t MbTcp_ConnCount(const MbTcp_Server *srv)
{
    uint32_t i;
    uint32_t n = 0U;

    if (srv == NULL)
    {
        return 0U;
    }
    for (i = 0U; i < MBTCP_MAX_CONN; i++)
    {
        n += (srv->conn[i].used != 0U) ? 1U : 0U;
    }
    return n;
}

MbTcp_Status MbTcp_CheckCompat(uint32_t header_version, uint32_t sig, uint32_t server_size, uint32_t config_size)
{
    if ((header_version != (uint32_t)MB_VERSION) || (sig != (uint32_t)MBTCP_LAYOUT_SIG) ||
        (server_size != (uint32_t)sizeof(MbTcp_Server)) || (config_size != (uint32_t)sizeof(MbTcp_Config)))
    {
        return MBTCP_ERR_COMPAT;
    }
    return MBTCP_OK;
}

#endif /* LWIP_TCP */
