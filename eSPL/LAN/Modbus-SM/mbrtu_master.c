/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Autometry (LICENSE at the repository root) */
/* Modbus RTU master, see mbrtu_master.h. */
#include <string.h>
#include "mbrtu_master.h"

/* MBSM-020 (UYG-08): 0 is "not initialised" (zeroed storage, failed MbRtuM_Init), so a master that was never set up
 * refuses requests instead of taking them as idle */
#define ST_NONE 0U
#define ST_IDLE 6U
#define ST_PEND 1U /* submitted, waiting for t3.5 of silence before sending */
#define ST_TX 2U   /* request being sent */
#define ST_WAIT 3U /* unicast: waiting for the response */
#define ST_PROC 4U /* a frame is being checked; the receive side does not touch the buffer */
#define ST_TURN 5U /* broadcast: turnaround delay */

#define ACT_QUIET 2U /* act_valid: the line has been quiet for t3.5 since act_us (MBSM-019) */

/* a 32-bit pattern while MbRtuM_Poll / MbRtuM_Abort runs (MBRTU-014: not a flag, so uninitialised memory is not
 * mistaken for a busy master except with a chance of 2^-32) */
#define POLL_BUSY 0x4D42524DUL

#define BAD_T15 0x01U
#define BAD_OVERRUN 0x02U
#define BAD_RXERR 0x04U

/* times in us for 11 bits per character, rounded up (as mbrtu_slave.c) */
#define TCH_NUM 11000000UL
#define T15_NUM 16500000UL
#define T35_NUM 38500000UL

/* RATIONALE (MBRTU-008): now_us may be read before the lock while an interrupt stamps a character (or TxDone) after
 * it; now_us - t then wraps to about 2^32. A difference with bit 31 set means "stamped after now_us": elapsed 0. */
static uint32_t Elapsed(uint32_t now_us, uint32_t t_us)
{
    uint32_t d = now_us - t_us;

    return ((d & 0x80000000UL) != 0U) ? 0U : d;
}

static void Lock(const MbRtuM_Master *m, int on)
{
    if (m->cfg.lock != NULL)
    {
        m->cfg.lock(m->cfg.port_ctx, on);
    }
}

MbM_Result MbRtuM_Init(MbRtuM_Master *m, const MbRtuM_Config *cfg)
{
    uint64_t hard;

    if (m == NULL)
    {
        return MBM_ERR_PARAM;
    }
    /* RATIONALE (MBRTU-014): MbRtuM_Poll keeps using cfg and the buffers after a callback returns */
    if (m->poll_busy == POLL_BUSY)
    {
        return MBM_ERR_STATE;
    }
    if ((cfg == NULL) || (cfg->send == NULL) || (cfg->tx_abort == NULL) || (cfg->baud == 0U) ||
        (cfg->response_timeout_us > MBRTUM_TIME_MAX_US) || (cfg->turnaround_us > MBRTUM_TIME_MAX_US))
    {
        /* MBSM-020: a failed Init leaves the master not initialised (ST_NONE), whatever it was before */
        (void)memset(m, 0, sizeof(*m));
        return MBM_ERR_PARAM;
    }
    (void)memset(m, 0, sizeof(*m));
    m->cfg = *cfg;
    if (cfg->baud > MBRTU_FAST_BAUD)
    {
        m->t15_us = MBRTU_T15_FAST_US;
        m->t35_us = MBRTU_T35_FAST_US;
    }
    else
    {
        m->t15_us = (uint32_t)((T15_NUM + cfg->baud - 1U) / cfg->baud);
        m->t35_us = (uint32_t)((T35_NUM + cfg->baud - 1U) / cfg->baud);
    }
    m->tch_us = (uint32_t)((TCH_NUM + cfg->baud - 1U) / cfg->baud);
    m->rsp_to_us = (cfg->response_timeout_us != 0U) ? cfg->response_timeout_us : MBRTUM_RSP_TIMEOUT_DEFAULT_US;
    m->turn_us = (cfg->turnaround_us != 0U) ? cfg->turnaround_us : MBRTUM_TURNAROUND_DEFAULT_US;
    /* RATIONALE: with continuous noise the line never falls silent for t3.5 and no frame ever ends; waiting stops one
     * longest frame plus t3.5 after the response timeout at the latest. Every time difference must stay < 2^31 us. */
    hard = (uint64_t)m->rsp_to_us + ((uint64_t)MBRTU_ADU_MAX * m->tch_us) + m->t35_us;
    if (hard > MBRTUM_TIME_MAX_US)
    {
        (void)memset(m, 0, sizeof(*m));
        return MBM_ERR_PARAM;
    }
    m->hard_us = (uint32_t)hard;
    m->last = MBM_OK;
    m->state = ST_IDLE;
    return MBM_OK;
}

MbM_Result MbRtuM_Submit(MbRtuM_Master *m, uint8_t address, const MbM_Request *req)
{
    uint16_t n;
    uint16_t crc;

    if ((m == NULL) || (req == NULL) || (address > MBRTU_ADDR_MAX))
    {
        return MBM_ERR_PARAM;
    }
    if (m->state == ST_NONE)
    {
        return MBM_ERR_STATE; /* MBSM-020: MbRtuM_Init not called or failed */
    }
    if (m->state != ST_IDLE)
    {
        return MBM_ERR_BUSY;
    }
    /* RATIONALE (MBRTU-003 seen from the master): a broadcast is executed by every slave without an answer; a read
     * there returns nothing and the slave refuses to execute it. Refused here so the error is the caller's, at once. */
    if ((address == MBRTU_ADDR_BROADCAST) && (MbM_BroadcastOk(req) == 0))
    {
        return MBM_ERR_PARAM;
    }
    n = MbM_Build(req, &m->tx_buf[1]);
    if (n == 0U)
    {
        return MBM_ERR_PARAM;
    }
    m->tx_buf[0] = address;
    crc = MbRtu_Crc16(m->tx_buf, (uint16_t)(n + 1U));
    m->tx_buf[n + 1U] = (uint8_t)(crc & 0xFFU);
    m->tx_buf[n + 2U] = (uint8_t)(crc >> 8);
    m->tx_len = (uint16_t)(n + 3U);
    m->req = *req;
    m->address = address;
    m->seen_bad = 0U;
    m->last_ex = 0U;
    m->pend_valid = 0U;
    m->state = ST_PEND; /* last: from here on MbRtuM_Poll may send */
    return MBM_OK;
}

void MbRtuM_RxByte(MbRtuM_Master *m, uint8_t b, uint32_t t_us)
{
    uint8_t st = m->state;

    if (st == ST_NONE)
    {
        return; /* not initialised: the receive interrupt is enabled only after MbRtuM_Init */
    }
    m->act_us = t_us;
    m->act_valid = 1U;
    if (st == ST_TX)
    {
        m->stats.rx_drop++; /* echo of the own request */
        return;
    }
    if (st == ST_TURN)
    {
        m->stats.bc_reply++;
        return;
    }
    if (st != ST_WAIT)
    {
        m->stats.stray++;
        return;
    }
    if (m->rx_len != 0U)
    {
        /* MBRTU-004: both stamps mark the same point of their character, the difference is one character time plus
         * the silence */
        uint32_t gap = t_us - m->last_us;
        uint32_t silence = (gap > m->tch_us) ? (gap - m->tch_us) : 0U;

        if (silence >= m->t35_us)
        {
            m->stats.lost++; /* MbRtuM_Poll did not take the previous frame in time; this one starts anew */
            m->rx_len = 0U;
            m->bad = 0U;
        }
        else if (silence > m->t15_us)
        {
            m->bad = (uint8_t)(m->bad | BAD_T15);
        }
        else
        {
            /* inside the frame */
        }
    }
    if (m->rx_len == 0U)
    {
        m->first_us = t_us;
    }
    if (m->rx_len < MBRTU_ADU_MAX)
    {
        m->rx_buf[m->rx_len] = b;
        m->rx_len = (uint16_t)(m->rx_len + 1U);
    }
    else
    {
        m->bad = (uint8_t)(m->bad | BAD_OVERRUN);
    }
    m->last_us = t_us;
}

void MbRtuM_RxError(MbRtuM_Master *m, uint32_t t_us)
{
    MbRtuM_RxByte(m, 0U, t_us);
    /* MBRTU-012: only a character taken into the frame marks it */
    if (m->state == ST_WAIT)
    {
        m->bad = (uint8_t)(m->bad | BAD_RXERR);
    }
}

void MbRtuM_TxDone(MbRtuM_Master *m, uint32_t t_us)
{
    if ((m == NULL) || (m->state != ST_TX))
    {
        return;
    }
    m->tx_end_us = t_us;
    m->act_us = t_us;
    m->act_valid = 1U;
    m->rx_len = 0U;
    m->bad = 0U;
    m->state = (m->address == MBRTU_ADDR_BROADCAST) ? ST_TURN : ST_WAIT;
}

/* ends the transaction: result, counters, idle. The caller calls cfg.done afterwards (outside the lock). */
static void Finish(MbRtuM_Master *m, MbM_Result res, uint8_t ex)
{
    m->last = res;
    m->last_ex = ex;
    switch (res)
    {
    case MBM_OK:
        if (m->address == MBRTU_ADDR_BROADCAST)
        {
            m->stats.broadcasts++;
        }
        else
        {
            m->stats.responses++;
        }
        break;
    case MBM_EXCEPTION:
        m->stats.responses++;
        m->stats.exceptions++;
        break;
    case MBM_ERR_TIMEOUT:
    case MBM_ERR_FRAME:
        m->stats.timeouts++;
        break;
    case MBM_ERR_RESPONSE:
        m->stats.bad_response++;
        break;
    case MBM_ERR_TX:
        m->stats.tx_timeout++;
        break;
    default:
        m->stats.aborted++;
        break;
    }
    m->rx_len = 0U;
    m->bad = 0U;
    m->state = ST_IDLE;
}

static void Notify(const MbRtuM_Master *m)
{
    if (m->cfg.done != NULL)
    {
        m->cfg.done(m->cfg.done_ctx, &m->req, m->last, m->last_ex);
    }
}

/* checks a taken frame; returns 1 when it completed the transaction, 0 when it was discarded */
static int Check_Frame(MbRtuM_Master *m, uint16_t len, uint8_t bad, uint32_t first, uint32_t end)
{
    uint16_t crc;
    uint8_t ex = 0U;
    MbM_Result res;

    if ((bad & BAD_OVERRUN) != 0U)
    {
        m->stats.overrun++;
    }
    else if ((bad & BAD_RXERR) != 0U)
    {
        m->stats.rx_err++;
    }
    else if (((bad & BAD_T15) != 0U) && (m->cfg.relaxed_timing == 0U))
    {
        m->stats.t15_err++;
    }
    else if (len < 4U)
    {
        m->stats.short_frame++;
    }
    else
    {
        crc = MbRtu_Crc16(m->rx_buf, (uint16_t)(len - 2U));
        if ((m->rx_buf[len - 2U] != (uint8_t)(crc & 0xFFU)) || (m->rx_buf[len - 1U] != (uint8_t)(crc >> 8)))
        {
            m->stats.crc_err++;
        }
        else if (m->rx_buf[0] != m->address)
        {
            m->stats.foreign++;
        }
        else if (Elapsed(first, m->tx_end_us) >= m->rsp_to_us)
        {
            /* RATIONALE: the frame started at or after the response timeout (MBSM-005: the same comparison as
             * MbRtuM_Poll, so a first character stamped exactly at the timeout gives one result in either order).
             * Accepting it would make the result depend on how late MbRtuM_Poll ran; the timeout is the contract
             * (the slave's reply_deadline_us, MBRTU-006, has the same reason: a late answer may already collide with
             * the master's next request). */
            m->stats.late++;
            Finish(m, MBM_ERR_TIMEOUT, 0U);
            return 1;
        }
        else
        {
            res = MbM_Parse(&m->req, &m->tx_buf[1], (uint16_t)(m->tx_len - 3U), &m->rx_buf[1], (uint16_t)(len - 3U),
                            &ex);
            if ((res == MBM_OK) || (res == MBM_EXCEPTION))
            {
                uint32_t rt = Elapsed(end, m->tx_end_us);

                if (rt > m->stats.rsp_max_us)
                {
                    m->stats.rsp_max_us = rt;
                }
            }
            Finish(m, res, ex);
            return 1;
        }
    }
    m->seen_bad = 1U;
    return 0;
}

static int Poll_Run(MbRtuM_Master *m, uint32_t now_us)
{
    uint8_t st;
    uint16_t len = 0U;
    uint8_t bad = 0U;
    uint32_t first = 0U;
    uint32_t end = 0U;
    int send = 0;
    int done = 0;

    Lock(m, 1);
    st = m->state;
    if (((st == ST_WAIT) || (st == ST_TURN)) && (Elapsed(m->tx_end_us, m->tx_start_us) > m->tx_limit_us))
    {
        /* RATIONALE (MBSM-005): MbRtuM_TxDone stamped past the TX watchdog limit. Had MbRtuM_Poll run first, the
         * watchdog would have ended the transaction; the stamp decides, not the order. The transmission is over:
         * no tx_abort. */
        Finish(m, MBM_ERR_TX, 0U);
        done = 1;
    }
    else if (st == ST_PEND)
    {
        if (m->act_valid == 0U)
        {
            /* first poll after MbRtuM_Init: the line state is unknown, wait one t3.5 from here */
            m->act_us = now_us;
            m->act_valid = 1U;
        }
        if (m->pend_valid == 0U)
        {
            m->pend_us = now_us;
            m->pend_valid = 1U;
        }
        if (Elapsed(now_us, m->pend_us) >= (m->rsp_to_us + m->t35_us))
        {
            /* RATIONALE: a line that never falls silent for t3.5 (a babbling node, a second master, an unbiased RS-485
             * pair picking up noise) would keep the request pending for ever with no result at all. Nothing was sent:
             * MBM_ERR_TX, as the TCP client reports a request it could not write. rsp_to_us + t35_us <= hard_us.
             * MBSM-005: checked before the line state, so a line that falls silent at or after the limit (or is found
             * silent by a late poll) does not put the request on the wire after the caller had to see it fail. */
            Finish(m, MBM_ERR_TX, 0U);
            done = 1;
        }
        else if ((m->act_valid == ACT_QUIET) || (Elapsed(now_us, m->act_us) >= m->t35_us))
        {
            m->stats.requests++;
            m->tx_start_us = (m->cfg.clock_us != NULL) ? m->cfg.clock_us(m->cfg.port_ctx) : now_us;
            m->tx_limit_us = ((uint32_t)m->tx_len * m->tch_us) + (uint32_t)MBRTU_TX_MARGIN_US;
            /* the state is set before send: a blocking port calls MbRtuM_TxDone from inside it */
            m->state = ST_TX;
            send = 1;
        }
        else
        {
            /* line busy: keep waiting */
        }
    }
    else if (st == ST_TX)
    {
        /* MBRTU-005: TX watchdog */
        if (Elapsed(now_us, m->tx_start_us) > m->tx_limit_us)
        {
            m->cfg.tx_abort(m->cfg.port_ctx);
            Finish(m, MBM_ERR_TX, 0U);
            done = 1;
        }
    }
    else if (st == ST_WAIT)
    {
        if ((m->rx_len != 0U) && (Elapsed(now_us, m->last_us) >= m->t35_us))
        {
            len = m->rx_len;
            bad = m->bad;
            first = m->first_us;
            end = m->last_us;
            m->state = ST_PROC; /* the receive side counts characters as stray from here on */
        }
        else if (((m->rx_len == 0U) && (Elapsed(now_us, m->tx_end_us) >= m->rsp_to_us)) ||
                 (Elapsed(now_us, m->tx_end_us) >= m->hard_us))
        {
            /* a frame still arriving at the hard limit (a line that never falls silent) is unusable traffic too */
            Finish(m, ((m->seen_bad != 0U) || (m->rx_len != 0U)) ? MBM_ERR_FRAME : MBM_ERR_TIMEOUT, 0U);
            done = 1;
        }
        else
        {
            /* still waiting */
        }
    }
    else if (st == ST_TURN)
    {
        if (Elapsed(now_us, m->tx_end_us) >= m->turn_us)
        {
            Finish(m, MBM_OK, 0U);
            done = 1;
        }
    }
    else if (st == ST_IDLE)
    {
        /* MBSM-019 (CC-15b): act_us is aged here, not only when a request is pending. A stamp older than 2^31 us
         * reads as "not yet" (Elapsed), so a request submitted 35.8 .. 71.6 min after the last line activity would
         * find a silent line busy and end with MBM_ERR_TX unsent. Once the line has been quiet for t3.5 the stamp is
         * no longer needed: ACT_QUIET says so until the next character or end of request. No stamp yet (0, right
         * after MbRtuM_Init) stays as it is: the first pending poll starts the wait. */
        if ((m->act_valid == 1U) && (Elapsed(now_us, m->act_us) >= m->t35_us))
        {
            m->act_valid = ACT_QUIET;
        }
    }
    else
    {
        /* ST_PROC: MbRtuM_Poll takes the frame outside the lock (re-entry is refused by poll_busy) */
    }
    Lock(m, 0);
    if (send != 0)
    {
        m->cfg.send(m->cfg.port_ctx, m->tx_buf, m->tx_len);
        return 0;
    }
    if (len != 0U)
    {
        done = Check_Frame(m, len, bad, first, end);
        if (done == 0)
        {
            Lock(m, 1);
            m->rx_len = 0U;
            m->bad = 0U;
            m->state = ST_WAIT;
            Lock(m, 0);
        }
    }
    if (done != 0)
    {
        Notify(m);
    }
    return done;
}

int MbRtuM_Poll(MbRtuM_Master *m, uint32_t now_us)
{
    int r;

    if ((m == NULL) || (m->poll_busy == POLL_BUSY) || (m->state == ST_NONE))
    {
        return 0;
    }
    m->poll_busy = POLL_BUSY;
    r = Poll_Run(m, now_us);
    m->poll_busy = 0U;
    return r;
}

int MbRtuM_Abort(MbRtuM_Master *m)
{
    int was;

    if ((m == NULL) || (m->poll_busy == POLL_BUSY) || (m->state == ST_NONE))
    {
        return 0;
    }
    m->poll_busy = POLL_BUSY;
    Lock(m, 1);
    was = (m->state != ST_IDLE) ? 1 : 0;
    if (was != 0)
    {
        if (m->state == ST_TX)
        {
            m->cfg.tx_abort(m->cfg.port_ctx);
        }
        Finish(m, MBM_ERR_ABORTED, 0U);
    }
    Lock(m, 0);
    if (was != 0)
    {
        Notify(m);
    }
    m->poll_busy = 0U;
    return was;
}

int MbRtuM_Busy(const MbRtuM_Master *m)
{
    return ((m != NULL) && (m->state != ST_IDLE) && (m->state != ST_NONE)) ? 1 : 0;
}

MbM_Result MbRtuM_Result(const MbRtuM_Master *m, uint8_t *exception)
{
    if (m == NULL)
    {
        return MBM_ERR_PARAM;
    }
    if (exception != NULL)
    {
        *exception = m->last_ex;
    }
    return (m->state == ST_NONE) ? MBM_ERR_STATE : m->last;
}

const MbRtuM_Stats *MbRtuM_GetStats(const MbRtuM_Master *m)
{
    return (m == NULL) ? NULL : &m->stats;
}

MbM_Result MbRtuM_CheckCompat(uint32_t header_version, uint32_t master_size, uint32_t config_size,
                              uint32_t request_size)
{
    if ((header_version != (uint32_t)MB_VERSION) || (master_size != (uint32_t)sizeof(MbRtuM_Master)) ||
        (config_size != (uint32_t)sizeof(MbRtuM_Config)) || (request_size != (uint32_t)sizeof(MbM_Request)))
    {
        return MBM_ERR_COMPAT;
    }
    return MBM_OK;
}
