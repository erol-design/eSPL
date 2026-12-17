/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Autometry (LICENSE at the repository root) */
/* Modbus RTU slave, see mbrtu_slave.h. */
#include <string.h>
#include "mbrtu_slave.h"

#define ST_RX 0U
#define ST_PROC 1U
#define ST_TX 2U

/* MbRtu_Slave.poll_busy while MbRtu_Poll runs (MBRTU-014): a 32-bit pattern, not a flag, so that uninitialised
 * memory given to MbRtu_Init is not mistaken for a busy slave except with a chance of 2^-32 (then MBRTU_ERR_STATE,
 * visible) */
#define POLL_BUSY 0x4D425250UL

#define BAD_T15 0x01U
#define BAD_OVERRUN 0x02U
#define BAD_RXERR 0x04U

/* times in us for 11 bits per character, rounded up: character = 11e6 / baud, t1.5 = 16.5e6 / baud,
 * t3.5 = 38.5e6 / baud */
#define TCH_NUM 11000000UL
#define T15_NUM 16500000UL
#define T35_NUM 38500000UL

uint16_t MbRtu_Crc16(const uint8_t *p, uint16_t n)
{
    uint16_t crc = 0xFFFFU;
    uint16_t i;
    uint8_t k;

    for (i = 0U; i < n; i++)
    {
        crc = (uint16_t)(crc ^ p[i]);
        for (k = 0U; k < 8U; k++)
        {
            crc = ((crc & 1U) != 0U) ? (uint16_t)((crc >> 1) ^ 0xA001U) : (uint16_t)(crc >> 1);
        }
    }
    return crc;
}

MbRtu_Status MbRtu_Init(MbRtu_Slave *s, const MbRtu_Config *cfg)
{
    /* RATIONALE (MBRTU-013): tx_abort is required. Without it the TX watchdog could only resume receiving: the port
     * might still be sending the old response from tx_buf while the next one is built there, and with a lost TC
     * interrupt the RS-485 driver would stay on and block the line, unseen. */
    if (s == NULL)
    {
        return MBRTU_ERR_PARAM;
    }
    /* RATIONALE (MBRTU-014): MbRtu_Poll keeps using cfg, rx_buf and tx_buf after the map callbacks and cfg.send return;
     * a reset from inside them would make it go on with cleared callbacks (NULL send) and buffers. */
    if (s->poll_busy == POLL_BUSY)
    {
        return MBRTU_ERR_STATE;
    }
    if ((cfg == NULL) || (cfg->map == NULL) || (cfg->send == NULL) || (cfg->tx_abort == NULL) ||
        (cfg->address == 0U) ||
        (cfg->address > MBRTU_ADDR_MAX) || (cfg->baud == 0U) || (Mb_IdentValid(cfg->map->ident) == 0))
    {
        return MBRTU_ERR_PARAM;
    }
    (void)memset(s, 0, sizeof(*s));
    s->cfg = *cfg;
    if (cfg->baud > MBRTU_FAST_BAUD)
    {
        s->t15_us = MBRTU_T15_FAST_US;
        s->t35_us = MBRTU_T35_FAST_US;
    }
    else
    {
        s->t15_us = (uint32_t)((T15_NUM + cfg->baud - 1U) / cfg->baud);
        s->t35_us = (uint32_t)((T35_NUM + cfg->baud - 1U) / cfg->baud);
    }
    s->tch_us = (uint32_t)((TCH_NUM + cfg->baud - 1U) / cfg->baud);
    s->state = ST_RX;
    return MBRTU_OK;
}

void MbRtu_RxByte(MbRtu_Slave *s, uint8_t b, uint32_t t_us)
{
    if (s->state != ST_RX)
    {
        s->stats.rx_drop++;
        return;
    }
    if (s->rx_len != 0U)
    {
        /* unsigned difference: correct across the wrap of the time stamp. Both time stamps mark the same point of their
         * character (its receive interrupt), so the difference is one character time plus the silence between them
         * (MBRTU-004): t1.5 / t3.5 are silences. A difference below one character (interrupt latency) is no silence. */
        uint32_t gap = t_us - s->last_us;
        uint32_t silence = (gap > s->tch_us) ? (gap - s->tch_us) : 0U;

        if (silence >= s->t35_us)
        {
            /* RATIONALE: the silence ended the previous frame, but MbRtu_Poll has not taken it yet; this character
             * starts the next frame, the old one is gone (half duplex: a master waits for the response, so this only
             * happens to frames of other slaves or with a main loop slower than a frame) */
            s->stats.lost++;
            s->rx_len = 0U;
            s->bad = 0U;
        }
        else if (silence > s->t15_us)
        {
            s->bad = (uint8_t)(s->bad | BAD_T15);
        }
        else
        {
            /* inside the frame */
        }
    }
    if (s->rx_len < MBRTU_ADU_MAX)
    {
        s->rx_buf[s->rx_len] = b;
        s->rx_len = (uint16_t)(s->rx_len + 1U);
    }
    else
    {
        s->bad = (uint8_t)(s->bad | BAD_OVERRUN); /* the rest is not stored; the frame is discarded */
    }
    s->last_us = t_us;
}

void MbRtu_RxError(MbRtu_Slave *s, uint32_t t_us)
{
    /* a broken character is still a character: it belongs to (or starts) a frame. While busy MbRtu_RxByte drops it. */
    MbRtu_RxByte(s, 0U, t_us);
    /* RATIONALE (MBRTU-012): only a character taken into the frame marks it. Rx_Restart runs in the main context
     * without the lock (rx_len = 0, bad = 0, then state = ST_RX); a flag set while busy could land between bad = 0 and
     * state = ST_RX, stay with the empty buffer and discard the next valid frame as rx_err. */
    if (s->state == ST_RX)
    {
        s->bad = (uint8_t)(s->bad | BAD_RXERR);
    }
}

/* RATIONALE (MBRTU-003): broadcast requests are necessarily writing commands (specification 2.2). A read, 0x17 (it
 * reads as well) or a custom code would run its callbacks for nobody: a read with a side effect (FIFO, clear on read)
 * would act unseen. Only the pure writes are executed. */
static int Broadcast_Fc(uint8_t fc)
{
    return (fc == 0x05U) || (fc == 0x06U) || (fc == 0x0FU) || (fc == 0x10U) || (fc == 0x15U) || (fc == 0x16U);
}

static void Lock(const MbRtu_Slave *s, int on)
{
    if (s->cfg.lock != NULL)
    {
        s->cfg.lock(s->cfg.port_ctx, on);
    }
}

/* the frame is done with: receive the next one */
static void Rx_Restart(MbRtu_Slave *s)
{
    s->rx_len = 0U;
    s->bad = 0U;
    s->state = ST_RX;
}

static int Poll_Run(MbRtu_Slave *s, uint32_t now_us)
{
    uint16_t len = 0U;
    uint8_t bad = 0U;
    uint8_t addr;
    uint16_t crc;
    uint16_t n;
    uint32_t end = 0U; /* time stamp of the last character of the frame */
    uint32_t t;

    Lock(s, 1);
    /* RATIONALE (MBRTU-005): a lost TC interrupt would leave the slave sending for good and, with the RS-485 driver on,
     * block the line for every device. The response has had its time on the line plus a margin: the port is told to
     * stop (driver off) and receiving resumes. Under the lock, so a TxDone in the interrupt cannot interleave.
     * RATIONALE (MBRTU-016, #424; MBRTU-008 for the watchdog): tx_start_us may come from clock_us, read after the port
     * read now_us; a now_us older than tx_start_us wrapped to about 2^32 and aborted a response that had just started.
     * Bit 31 set means "older than the response time stamp": no time of the watchdog has passed yet. */
    if ((s->state == ST_TX) && ((((uint32_t)(now_us - s->tx_start_us)) & 0x80000000U) == 0U) &&
        ((uint32_t)(now_us - s->tx_start_us) > s->tx_limit_us))
    {
        s->stats.tx_timeout++;
        s->cfg.tx_abort(s->cfg.port_ctx); /* never NULL: MbRtu_Init refuses it (MBRTU-013) */
        Rx_Restart(s);
    }
    /* RATIONALE (MBRTU-008): the port reads now_us before the lock is taken here, so a character stamped by the receive
     * interrupt in between is newer than now_us; now_us - last_us then wraps to about 2^32 and would end the frame in
     * its middle (short and CRC-broken frames on the board, #395). A difference with bit 31 set means "stamped after
     * now_us": the frame is still arriving. */
    if ((s->state == ST_RX) && (s->rx_len != 0U) && (((uint32_t)(now_us - s->last_us) & 0x80000000U) == 0U) &&
        ((uint32_t)(now_us - s->last_us) >= s->t35_us))
    {
        len = s->rx_len;
        bad = s->bad;
        end = s->last_us;
        s->state = ST_PROC; /* the receive side drops characters from here on */
    }
    Lock(s, 0);
    if (len == 0U)
    {
        return 0;
    }
    s->stats.frames++;
    if ((bad & BAD_OVERRUN) != 0U)
    {
        s->stats.overrun++;
    }
    else if ((bad & BAD_RXERR) != 0U)
    {
        s->stats.rx_err++;
    }
    else if (((bad & BAD_T15) != 0U) && (s->cfg.relaxed_timing == 0U))
    {
        s->stats.t15_err++;
    }
    else if (len < 4U)
    {
        s->stats.short_frame++;
    }
    else
    {
        crc = MbRtu_Crc16(s->rx_buf, (uint16_t)(len - 2U));
        if ((s->rx_buf[len - 2U] != (uint8_t)(crc & 0xFFU)) || (s->rx_buf[len - 1U] != (uint8_t)(crc >> 8)))
        {
            s->stats.crc_err++;
        }
        else
        {
            addr = s->rx_buf[0];
            if ((addr != MBRTU_ADDR_BROADCAST) && (addr != s->cfg.address))
            {
                s->stats.not_mine++;
            }
            else if ((addr == MBRTU_ADDR_BROADCAST) && !Broadcast_Fc(s->rx_buf[1]))
            {
                s->stats.bc_refused++;
            }
            else
            {
                /* MBTCP-042: the time of Mb_PduProcess (map callbacks included) with the optional clock_us; the
                 * reading after it is the response time as well (reply_deadline_us, TX watchdog start) */
                t = (s->cfg.clock_us != NULL) ? s->cfg.clock_us(s->cfg.port_ctx) : now_us;
                n = Mb_PduProcess(s->cfg.map, &s->rx_buf[1], (uint16_t)(len - 3U), &s->tx_buf[1]);
                if (s->cfg.clock_us != NULL)
                {
                    uint32_t t1 = s->cfg.clock_us(s->cfg.port_ctx);

                    if ((uint32_t)(t1 - t) > s->stats.cb_max_us)
                    {
                        s->stats.cb_max_us = (uint32_t)(t1 - t);
                    }
                    t = t1;
                }
                if (addr == MBRTU_ADDR_BROADCAST)
                {
                    s->stats.broadcasts++; /* executed, never answered (specification 2.2) */
                }
                else if (n == 0U)
                {
                    s->stats.no_reply++;
                }
                else
                {
                    /* RATIONALE (MBRTU-006): past the deadline the master has given up and may already be sending its
                     * retry; a response now would collide with it or be matched to the wrong request. The request has
                     * been executed (a write is applied): only the response is suppressed. */
                    if ((s->cfg.reply_deadline_us != 0U) && ((uint32_t)(t - end) > s->cfg.reply_deadline_us))
                    {
                        s->stats.late++;
                        Rx_Restart(s);
                        return 0;
                    }
                    s->tx_buf[0] = addr;
                    crc = MbRtu_Crc16(s->tx_buf, (uint16_t)(n + 1U));
                    s->tx_buf[n + 1U] = (uint8_t)(crc & 0xFFU);
                    s->tx_buf[n + 2U] = (uint8_t)(crc >> 8);
                    s->stats.responses++;
                    if ((s->tx_buf[1] & 0x80U) != 0U)
                    {
                        s->stats.exceptions++;
                    }
                    s->rx_len = 0U; /* the request is consumed: nothing pending while the response is sent */
                    s->bad = 0U;
                    s->tx_start_us = t;
                    s->tx_limit_us = ((uint32_t)(n + 3U) * s->tch_us) + (uint32_t)MBRTU_TX_MARGIN_US;
                    /* RATIONALE: the state is set before send, as a blocking port calls MbRtu_TxDone from inside it */
                    s->state = ST_TX;
                    s->cfg.send(s->cfg.port_ctx, s->tx_buf, (uint16_t)(n + 3U));
                    return 1;
                }
            }
        }
    }
    Rx_Restart(s);
    return 0;
}

int MbRtu_Poll(MbRtu_Slave *s, uint32_t now_us)
{
    int r;

    if (s == NULL)
    {
        return 0;
    }
    s->poll_busy = POLL_BUSY; /* MbRtu_Init refused until Poll_Run returns (MBRTU-014) */
    r = Poll_Run(s, now_us);
    s->poll_busy = 0U;
    return r;
}

void MbRtu_TxDone(MbRtu_Slave *s)
{
    if ((s != NULL) && (s->state == ST_TX))
    {
        Rx_Restart(s);
    }
}

const MbRtu_Stats *MbRtu_GetStats(const MbRtu_Slave *s)
{
    return (s == NULL) ? NULL : &s->stats;
}

MbRtu_Status MbRtu_CheckCompat(uint32_t header_version, uint32_t slave_size, uint32_t config_size)
{
    if ((header_version != (uint32_t)MB_VERSION) || (slave_size != (uint32_t)sizeof(MbRtu_Slave)) ||
        (config_size != (uint32_t)sizeof(MbRtu_Config)))
    {
        return MBRTU_ERR_COMPAT;
    }
    return MBRTU_OK;
}
