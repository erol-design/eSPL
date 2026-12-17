/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Autometry (LICENSE at the repository root) */
/* Modbus RTU master (serial line, RS-232 / RS-485), family independent: no SPL or device header. Requests and responses
 * through mb_master.c; CRC-16 and the RTU timing constants are shared with mbrtu_slave.h.
 * Reference: MODBUS over Serial Line Specification and Implementation Guide V1.02 (modbus.org, 2006-12-20), sections
 * 2.4 (master / slave, response timeout, turnaround delay), 2.5.1 (RTU framing, t1.5 / t3.5, CRC).
 *
 * Port: the same contract as the RTU slave (mbrtu_slave.h), so one UART port layer serves both:
 *   - receive interrupt: MbRtuM_RxByte(m, byte, t_us) for every character, MbRtuM_RxError(m, t_us) for a character with
 *     a framing / parity / noise error; t_us a free-running 32-bit microsecond counter (1 MHz timer, wraps from
 *     0xFFFFFFFF to 0; not DWT / MHz, MBRTU-010), taken at the same point of every character;
 *   - cfg.send starts the transmission of a request (RS-485: driver enable first); when the last stop bit has left
 *     (UART TC) the port turns the driver off and calls MbRtuM_TxDone(m, t_us) with the same counter. Characters that
 *     arrive while the request is sent (the echo of a transceiver whose receiver stays on) are dropped (rx_drop).
 *     A port that hands characters over late (receive FIFO threshold, DMA) must deliver the whole echo before
 *     MbRtuM_TxDone: an echo taken after it is received as a frame, and the echo of 0x05 / 0x06 / 0x16 equals the
 *     expected answer (MBM_OK with no slave present);
 *   - main loop: MbRtuM_Poll(m, now_us) often (at least every t3.5 for the shortest transaction time), also while
 *     idle: there it ages the last line activity, which must be seen at least once every 2^31 us (35.8 min) or the
 *     next request may find a silent line busy (MBSM-019). now_us may be read before the call: a time stamp newer
 *     than now_us counts as "just now" (MBRTU-008);
 *   - cfg.lock (optional): masks the receive interrupt (and the TC interrupt that calls MbRtuM_TxDone) around the few
 *     lines where MbRtuM_Poll takes a frame or changes the state; NULL when everything runs in one context.
 *
 * Transaction (one at a time per master object):
 *   1. MbRtuM_Submit(m, address, &req) checks and builds the frame (address, PDU, CRC); nothing is sent yet.
 *   2. MbRtuM_Poll sends it once the line has been quiet for t3.5 (since the last received character, the end of the
 *      last request, or the first poll after MbRtuM_Init). A line that does not fall silent within response timeout +
 *      t3.5 from the first poll (a babbling node, a second master, noise) ends the transaction with MBM_ERR_TX:
 *      nothing was sent. The limit is checked before the line state: a poll at or after it never sends.
 *   3. Unicast: after MbRtuM_TxDone the response timeout runs. Frames are taken at t3.5 of silence and checked like
 *      the slave does (length, CRC, character errors, t1.5 unless relaxed_timing); a broken frame or one from another
 *      address is counted and discarded, the master keeps waiting for the right one until the timeout. A frame from the
 *      right address completes the transaction with MbM_Parse's result (MBM_OK / MBM_EXCEPTION / MBM_ERR_RESPONSE).
 *      A frame whose first character came before the timeout is received to its end; at the timeout with nothing
 *      usable the result is MBM_ERR_TIMEOUT, or MBM_ERR_FRAME when only discarded frames came.
 *   4. Broadcast (address 0, writes only, MbM_BroadcastOk): after MbRtuM_TxDone the turnaround delay runs, then the
 *      transaction ends with MBM_OK. Characters during it are counted (bc_reply: a slave answered a broadcast).
 *   5. The result is kept (MbRtuM_Result) and cfg.done is called from MbRtuM_Poll; the next request may be submitted
 *      from inside cfg.done.
 *
 * Every deadline (response timeout, send limit, TX watchdog) is decided by the time stamps only, not by whether
 * MbRtuM_Poll or the interrupt side ran first: a first character stamped at or after the timeout is late, a
 * MbRtuM_TxDone stamped past the watchdog limit ends the transaction with MBM_ERR_TX like the watchdog would.
 *
 * No automatic retry (README "Master: errors stay visible"): after MBM_ERR_TIMEOUT a write may have been executed; only
 * the application knows whether repeating it is safe. TX watchdog as the slave (MBRTU-005): no MbRtuM_TxDone within
 * the request's time on the line + MBRTU_TX_MARGIN_US ends the transaction with MBM_ERR_TX after cfg.tx_abort
 * (required, MBRTU-013).
 *
 * Memory: MbRtuM_Master 752 bytes on Cortex-M (receive and request buffers); no heap. Code about 1.7 KB (Cortex-M4,
 * gcc -Os) plus mb_master.c (1.5 KB) and mb_pdu.c. Stack: MbRtuM_Poll plus
 * MbM_Parse, below 100 bytes, plus cfg.done. */
#ifndef MBRTU_MASTER_H
#define MBRTU_MASTER_H

#include <stdint.h>
#include "mb_pdu.h"
#include "mb_master.h"
#include "mbrtu_slave.h" /* MBRTU_ADU_MAX, MBRTU_ADDR_*, MBRTU_*_FAST_*, MBRTU_TX_MARGIN_US, MbRtu_Crc16 */

#ifdef __cplusplus
extern "C"
{
#endif

/* defaults for cfg values left 0 (specification 2.4.1: response timeout in the range of one second, turnaround delay
 * 100..200 ms) */
#define MBRTUM_RSP_TIMEOUT_DEFAULT_US 1000000UL
#define MBRTUM_TURNAROUND_DEFAULT_US 100000UL
/* MBRTU-008 / MBRTU-010: every time difference must stay below 2^31 us */
#define MBRTUM_TIME_MAX_US 0x7FFFFFFFUL

    typedef struct
    {
        uint32_t baud;              /* for t1.5 / t3.5; above 19 200 the fixed 750 / 1750 us */
        uint8_t relaxed_timing;     /* 1: a silence > t1.5 inside a response does not discard it (mbrtu_slave.h) */
        uint32_t response_timeout_us; /* from MbRtuM_TxDone; 0: MBRTUM_RSP_TIMEOUT_DEFAULT_US */
        uint32_t turnaround_us;     /* broadcast delay after MbRtuM_TxDone; 0: MBRTUM_TURNAROUND_DEFAULT_US */
        /* starts sending len bytes (address .. CRC); buf stays valid until MbRtuM_TxDone or cfg.tx_abort. Called from
         * MbRtuM_Poll. */
        void (*send)(void *port_ctx, const uint8_t *buf, uint16_t len);
        /* required: stop the transmission and turn the RS-485 driver off (TX watchdog, MbRtuM_Abort); called from
         * MbRtuM_Poll / MbRtuM_Abort inside cfg.lock */
        void (*tx_abort)(void *port_ctx);
        void (*lock)(void *port_ctx, int lock); /* optional, see the file header */
        void *port_ctx;                         /* first argument of send, tx_abort, lock, clock_us */
        /* optional: the time base of the time stamps, read right before cfg.send (TX watchdog start); NULL: now_us */
        uint32_t (*clock_us)(void *port_ctx);
        /* optional: called from MbRtuM_Poll / MbRtuM_Abort once per transaction with its request (the copy kept by the
         * master), result and exception code (0 unless MBM_EXCEPTION). req points at the master's copy: a
         * MbRtuM_Submit from inside done overwrites it, so read req before submitting the next request */
        void (*done)(void *done_ctx, const MbM_Request *req, MbM_Result res, uint8_t exception);
        void *done_ctx;
    } MbRtuM_Config;

    typedef struct
    {
        uint32_t requests;     /* requests sent (broadcasts included) */
        uint32_t responses;    /* responses accepted (MBM_OK + MBM_EXCEPTION) */
        uint32_t exceptions;   /* subset of responses */
        uint32_t broadcasts;   /* broadcasts completed */
        uint32_t timeouts;     /* MBM_ERR_TIMEOUT + MBM_ERR_FRAME */
        uint32_t bad_response; /* MBM_ERR_RESPONSE */
        uint32_t tx_timeout;   /* MBM_ERR_TX: no MbRtuM_TxDone in time, or the line never quiet before sending */
        uint32_t aborted;      /* MBM_ERR_ABORTED */
        /* discarded frames while waiting for a response */
        uint32_t crc_err;
        uint32_t short_frame;  /* fewer than 4 bytes */
        uint32_t overrun;      /* more than MBRTU_ADU_MAX bytes */
        uint32_t rx_err;       /* character with a line error */
        uint32_t t15_err;      /* silence > t1.5 inside the frame (not with relaxed_timing) */
        uint32_t foreign;      /* valid frame from another address than the request's */
        uint32_t late;         /* frame that started after the response timeout: not accepted (MBM_ERR_TIMEOUT) */
        /* counted in the receive interrupt: volatile (MBRTU-011) */
        volatile uint32_t rx_drop;  /* characters while the request is sent (echo) */
        volatile uint32_t stray;    /* characters with no transaction waiting for them (idle, before send, late) */
        volatile uint32_t lost;     /* frame overwritten by the next one before MbRtuM_Poll took it */
        volatile uint32_t bc_reply; /* characters during a broadcast turnaround */
        uint32_t rsp_max_us;   /* longest time from MbRtuM_TxDone to the end of an accepted response */
    } MbRtuM_Stats;

    /* PRIVATE: read through the functions below. */
    typedef struct
    {
        MbRtuM_Config cfg;
        uint32_t tch_us;
        uint32_t t15_us;
        uint32_t t35_us;
        uint32_t rsp_to_us;
        uint32_t turn_us;
        uint32_t hard_us;           /* rsp_to_us + one longest frame + t3.5: end of waiting even on a line that never
                                       falls silent */
        volatile uint32_t first_us; /* time stamp of the first character of the frame being received */
        volatile uint32_t last_us; /* time stamp of the last received character */
        volatile uint32_t act_us;  /* last line activity: received character or end of a request */
        volatile uint8_t act_valid; /* 0 right after MbRtuM_Init, 1 act_us holds a time, 2 quiet for t3.5 since */
        volatile uint8_t state;     /* MBRTUM_ST_* of mbrtu_master.c */
        volatile uint8_t bad;       /* BAD_* of the frame being received */
        uint8_t seen_bad;           /* a discarded frame came during this transaction */
        volatile uint16_t rx_len;
        uint16_t tx_len;
        uint8_t address;            /* of the running transaction */
        uint8_t last_ex;
        uint8_t pend_valid;         /* pend_us holds the first poll of the pending request */
        MbM_Result last;            /* result of the last completed transaction */
        volatile uint32_t tx_end_us; /* MbRtuM_TxDone time stamp */
        uint32_t tx_start_us;
        uint32_t tx_limit_us;
        uint32_t pend_us;           /* first MbRtuM_Poll that saw the request pending (send limit) */
        uint32_t poll_busy;         /* fixed marker while MbRtuM_Poll / MbRtuM_Abort runs (MBRTU-014) */
        MbM_Request req;
        uint8_t rx_buf[MBRTU_ADU_MAX];
        uint8_t tx_buf[MBRTU_ADU_MAX];
        MbRtuM_Stats stats;
    } MbRtuM_Master;

    /* Checks cfg and resets the master (idle, counters zero, last result MBM_OK). Preconditions as MbRtu_Init: the port
     * is quiet (receive interrupt not enabled yet, no request being sent). MBM_ERR_PARAM: NULL, baud 0, send or
     * tx_abort NULL, a timeout over MBRTUM_TIME_MAX_US; the master is then cleared and not initialised (MBSM-020).
     * MBM_ERR_STATE: called from inside MbRtuM_Poll / MbRtuM_Abort of the same master (a callback), nothing changed.
     * A master not initialised (zeroed storage, failed Init) refuses Submit with MBM_ERR_STATE, MbRtuM_Result returns
     * MBM_ERR_STATE, Poll / Abort / Busy return 0 and received characters are ignored. */
    MbM_Result MbRtuM_Init(MbRtuM_Master *m, const MbRtuM_Config *cfg);

    /* Starts a transaction to slave 'address' (1..247, or 0 for a broadcast write). The request is copied, its buffers
     * stay in use until the transaction completes. MBM_OK, MBM_ERR_BUSY (one is running), MBM_ERR_STATE (master not
     * initialised), MBM_ERR_PARAM (NULL, address 248..255, MbM_Build refused the request, broadcast of a code that is
     * not a write). Allowed from cfg.done. */
    MbM_Result MbRtuM_Submit(MbRtuM_Master *m, uint8_t address, const MbM_Request *req);

    /* Receive side, interrupt context allowed. */
    void MbRtuM_RxByte(MbRtuM_Master *m, uint8_t b, uint32_t t_us);
    void MbRtuM_RxError(MbRtuM_Master *m, uint32_t t_us);
    /* Port: the last character of the request has left the line; t_us its time stamp. Interrupt context allowed; may
     * be called from inside cfg.send (a blocking port). No effect when no request is being sent. */
    void MbRtuM_TxDone(MbRtuM_Master *m, uint32_t t_us);

    /* Main loop: sends a submitted request once the line is quiet, runs the TX watchdog, takes and checks response
     * frames, ends the transaction at its timeout / turnaround. Returns 1 when a transaction completed in this call. */
    int MbRtuM_Poll(MbRtuM_Master *m, uint32_t now_us);

    /* Ends the running transaction with MBM_ERR_ABORTED (cfg.tx_abort first if its request is being sent; a request
     * already sent may have been executed). Returns 1 when one was running. Not from cfg.done of the same master. */
    int MbRtuM_Abort(MbRtuM_Master *m);

    /* 1 while a transaction runs (submitted, sending, waiting). */
    int MbRtuM_Busy(const MbRtuM_Master *m);

    /* Result of the last completed transaction, its exception code in *exception (may be NULL). */
    MbM_Result MbRtuM_Result(const MbRtuM_Master *m, uint8_t *exception);

    const MbRtuM_Stats *MbRtuM_GetStats(const MbRtuM_Master *m);

    /* Header / binary check (version of mb_pdu.h, sizeof MbRtuM_Master, MbRtuM_Config, MbM_Request). */
    MbM_Result MbRtuM_CheckCompat(uint32_t header_version, uint32_t master_size, uint32_t config_size,
                                  uint32_t request_size);
#define MBRTUM_CHECK_COMPAT()                                                                                          \
    MbRtuM_CheckCompat(MB_VERSION, (uint32_t)sizeof(MbRtuM_Master), (uint32_t)sizeof(MbRtuM_Config),                    \
                       (uint32_t)sizeof(MbM_Request))

#ifdef __cplusplus
}
#endif

#endif /* MBRTU_MASTER_H */
