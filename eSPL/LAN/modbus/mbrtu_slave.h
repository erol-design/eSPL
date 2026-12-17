/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Autometry (LICENSE at the repository root) */
/* Modbus RTU slave (serial line, RS-232 / RS-485), family independent: no SPL or device header. The application layer
 * is mb_pdu.c (the same Mb_Map as the TCP server).
 * Reference: MODBUS over Serial Line Specification and Implementation Guide V1.02 (modbus.org, 2006-12-20), sections
 * 2.4 (addressing), 2.5.1 (RTU framing, t1.5 / t3.5, CRC) and 2.6 (CRC-16); MODBUS Application Protocol V1.1b3.
 *
 * Port (the application's UART code, MBRTU-001):
 *   - receive interrupt (or DMA half / byte callback): MbRtu_RxByte(slave, byte, t_us) for every received character,
 *     t_us a free-running microsecond time stamp taken at the same point of every character (in the receive interrupt;
 *     only the differences count). The counter must count microseconds over all 32 bits and wrap from 0xFFFFFFFF to
 *     0 (about every 71.6 min): a 32-bit timer at 1 MHz (STM32 TIM2 / TIM5). DWT->CYCCNT / clock MHz is NOT such a
 *     counter: the quotient jumps back to 0 every 2^32 / f_cpu (25.6 s at 168 MHz) and the frame around the jump is
 *     lost (MBRTU-010); extend it first (README "RTU slave"). A character with a framing, parity or noise error:
 *     MbRtu_RxError(slave, t_us);
 *   - main loop: MbRtu_Poll(slave, now_us) often enough (at least every t3.5, 1.75 ms above 19 200 baud, for the
 *     shortest response time; a slower loop only delays the response). now_us may be read before the call, outside
 *     the lock: a character stamped after it counts as just received (MBRTU-008), a now_us older than the response's
 *     time stamp (clock_us) as no TX watchdog time passed (MBRTU-016); the gap between two calls stays
 *     below 2^31 us. The map callbacks run inside MbRtu_Poll, never in an interrupt;
 *   - cfg.send starts the transmission of a response (RS-485: driver enable on first); when the last stop bit has left
 *     (UART TC, not TXE) the port turns the driver off and calls MbRtu_TxDone(slave);
 *   - cfg.lock (optional): disables / enables the receive interrupt around the few lines in MbRtu_Poll that take a
 *     frame from it. Needed whenever MbRtu_RxByte runs in an interrupt; NULL when both run in the same context.
 *
 * Framing: a frame ends with a silence of at least t3.5 (3.5 character times of 11 bits; above 19 200 baud a fixed
 * 1750 us, t1.5 750 us, specification 2.5.1.1). The frame is taken when MbRtu_Poll sees that silence. A frame shorter
 * than 4 bytes, with a wrong CRC, a character error, more than MBRTU_ADU_MAX bytes or a silence of more than t1.5
 * between two of its characters (not with relaxed_timing) is discarded without a response and counted. Address 0 is
 * a broadcast: a write (0x05 0x06 0x0F 0x10 0x15 0x16) is executed and not answered, any other function code (reads,
 * 0x17, custom codes) is not executed (specification 2.2, MBRTU-003). Other addresses than the slave's own are
 * ignored; so are 248..255 (reserved).
 * Half duplex: characters that arrive while a frame is processed or a response is being sent are dropped (rx_drop).
 * A frame that is still waiting for MbRtu_Poll when the next one starts (t3.5 later) is lost (counted in lost).
 * TX watchdog (MBRTU-005): a response whose MbRtu_TxDone has not come once its time on the line (11 bits per
 * character) plus MBRTU_TX_MARGIN_US has passed since cfg.send is ended by MbRtu_Poll: cfg.tx_abort (required,
 * MBRTU-013) stops the transmission and turns the RS-485 driver off, the slave receives again (counted in
 * tx_timeout). Without it a port that lost its TC interrupt would leave the slave busy for good and, with the
 * driver on, block the whole line.
 * Late responses (MBRTU-006, optional): with cfg.reply_deadline_us a response that would start more than that after
 * the last character of its request (a main loop that stalled, a slow map callback) is not sent (counted in late);
 * the master has given up on it, and a reply now could collide with its retry or another slave's response. The
 * request is still executed: a write is applied, the master sees a timeout and must treat the outcome as unknown.
 * cfg.clock_us (optional) gives the time right before cfg.send, so the map callbacks count as well.
 *
 * Memory: MbRtu_Slave 648 bytes on Cortex-M (receive and response buffers); no heap. Code about 0.8 KB (Cortex-M4,
 * gcc -Os) plus mb_pdu.c. Stack: MbRtu_Poll 24 + Mb_PduProcess about 600 bytes + the map callback. */
#ifndef MBRTU_SLAVE_H
#define MBRTU_SLAVE_H

#include <stdint.h>
#include "mb_pdu.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define MBRTU_ADU_MAX 256U          /* address + PDU (253) + CRC (2) */
#if MBRTU_ADU_MAX != (1U + MB_PDU_MAX + 2U)
#error "mbrtu_slave: MBRTU_ADU_MAX must be address + MB_PDU_MAX + CRC (MBTCP-038)"
#endif
#define MBRTU_ADDR_BROADCAST 0U
#define MBRTU_ADDR_MAX 247U         /* 248..255 reserved (specification 2.2) */
#define MBRTU_FAST_BAUD 19200UL     /* above this baud rate t1.5 / t3.5 are fixed */
#define MBRTU_T15_FAST_US 750U
#define MBRTU_T35_FAST_US 1750U

/* TX watchdog (MBRTU-005): time allowed on top of the response's time on the line between cfg.send and MbRtu_TxDone
 * (start latency of the port, driver enable delay, UART FIFO). The response is ended once more than that has passed. */
#ifndef MBRTU_TX_MARGIN_US
#define MBRTU_TX_MARGIN_US 20000U
#endif

    typedef enum
    {
        MBRTU_OK = 0,
        MBRTU_ERR_PARAM, /* NULL pointer, map, send or tx_abort NULL, address not 1..247, baud 0, map->ident not usable
                            (Mb_IdentValid) */
        MBRTU_ERR_STATE, /* MbRtu_Init called while MbRtu_Poll of this slave runs (from a map callback, send, lock,
                            tx_abort or clock_us; MBRTU-014): nothing is changed */
        MBRTU_ERR_COMPAT /* MbRtu_CheckCompat: header and mbrtu_slave.c binary differ (version or size, MBTCP-044) */
    } MbRtu_Status;

    typedef struct
    {
        uint8_t address;   /* own slave address 1..247 */
        /* 0 (default, specification 2.5.1.1): a silence of more than t1.5 between two characters discards the frame.
         * 1: only t3.5 separates frames, the CRC catches the rest; for masters that leave gaps inside a frame (USB
         * adapters, soft UARTs) and for ports without a time stamp per character (DMA blocks), MBRTU-004 */
        uint8_t relaxed_timing;
        uint32_t baud;     /* for t1.5 / t3.5; any value above 19 200 gives the fixed 750 / 1750 us */
        const Mb_Map *map; /* must stay valid while the slave is used */
        /* starts sending len bytes (address .. CRC); buf stays valid until MbRtu_TxDone or cfg.tx_abort. Called from
         * MbRtu_Poll. */
        void (*send)(void *port_ctx, const uint8_t *buf, uint16_t len);
        /* optional: lock != 0 masks the receive interrupt, 0 unmasks it (see the file header) */
        void (*lock)(void *port_ctx, int lock);
        void *port_ctx; /* first argument of send, lock, tx_abort and clock_us */
        /* required (MBRTU-005, MBRTU-013: NULL is refused by MbRtu_Init): called from MbRtu_Poll, inside cfg.lock, when
         * the TX watchdog ends a response whose MbRtu_TxDone did not come: stop the transmission (DMA / TXE / TC
         * interrupt) and turn the RS-485 driver off; buf of cfg.send is reused after it returns. May call MbRtu_TxDone
         * (no effect then). */
        void (*tx_abort)(void *port_ctx);
        /* optional (MBRTU-006): 0 (default) off. A response ready more than this many us after the time stamp of the
         * last character of its request is not sent (stats.late), the request is executed all the same. Set it below
         * the master's response timeout. */
        uint32_t reply_deadline_us;
        /* optional (MBRTU-006): the same microsecond counter as the time stamps of MbRtu_RxByte, read in MbRtu_Poll
         * right before a response is sent: reply_deadline_us then includes the map callbacks, and the TX watchdog
         * starts at the send. NULL: the now_us given to MbRtu_Poll (the callbacks then count against
         * MBRTU_TX_MARGIN_US and are not seen by reply_deadline_us). */
        uint32_t (*clock_us)(void *port_ctx);
    } MbRtu_Config;

    typedef struct
    {
        uint32_t frames;     /* frames taken by MbRtu_Poll (every outcome below) */
        uint32_t responses;  /* responses sent (exceptions included) */
        uint32_t exceptions; /* subset of responses: exception responses */
        uint32_t broadcasts; /* address 0, write executed without a response */
        uint32_t bc_refused; /* address 0 with a function code that is not a write: not executed (MBRTU-003) */
        uint32_t not_mine;   /* other slave addresses (and 248..255), ignored */
        uint32_t no_reply;   /* own address, function code 0x80..0xFF: not a request, not answered (MBTCP-004) */
        uint32_t crc_err;    /* discarded: CRC mismatch */
        uint32_t short_frame; /* discarded: fewer than 4 bytes */
        uint32_t overrun;    /* discarded: more than MBRTU_ADU_MAX bytes */
        uint32_t rx_err;     /* discarded: a character with framing / parity / noise error (MbRtu_RxError) */
        uint32_t t15_err;    /* discarded: silence > t1.5 inside the frame (not with relaxed_timing) */
        /* rx_drop and lost are counted in the receive interrupt (MbRtu_RxByte) and read in the main context: volatile,
         * so a reader polling them sees each update (MBRTU-011). The other counters change in MbRtu_Poll only. */
        volatile uint32_t rx_drop; /* characters dropped while busy (processing or sending) */
        volatile uint32_t lost;    /* frames overwritten by the next one before MbRtu_Poll took them */
        uint32_t tx_timeout; /* responses ended by the TX watchdog: no MbRtu_TxDone in time (MBRTU-005) */
        uint32_t late;       /* own address, executed, response not sent: past reply_deadline_us (MBRTU-006) */
        /* MBTCP-042: longest Mb_PduProcess call in us (the map callbacks included), measured with cfg.clock_us; stays 0
         * without it. Shows a callback that blocks (README "Long operations"): the response, and with it the master,
         * waits that long, and a value near reply_deadline_us means late (suppressed) responses. */
        uint32_t cb_max_us;
    } MbRtu_Stats;

    /* PRIVATE: members are read through MbRtu_GetStats; the rest is the library's own state. */
    typedef struct
    {
        MbRtu_Config cfg;
        uint32_t tch_us; /* one character (11 bits) */
        uint32_t t15_us;
        uint32_t t35_us;
        volatile uint32_t last_us; /* time stamp of the last received character */
        volatile uint16_t rx_len;
        volatile uint8_t bad;    /* MBRTU_BAD_* of the frame being received */
        volatile uint8_t state;  /* 0 receiving, 1 processing, 2 sending */
        uint32_t tx_start_us;    /* time of cfg.send (clock_us or now_us of MbRtu_Poll; TX watchdog) */
        uint32_t tx_limit_us;    /* time on the line of the response + MBRTU_TX_MARGIN_US */
        uint32_t poll_busy;      /* a fixed marker while MbRtu_Poll runs, otherwise 0: MbRtu_Init refused (MBRTU-014) */
        uint8_t rx_buf[MBRTU_ADU_MAX];
        uint8_t tx_buf[MBRTU_ADU_MAX];
        MbRtu_Stats stats;
    } MbRtu_Slave;

    /* Checks cfg and resets the slave (buffers, state, counters). The slave is then receiving.
     * Preconditions (MBRTU-014): the port is quiet, i.e. the receive interrupt that calls MbRtu_RxByte / MbRtu_RxError
     * is not enabled yet (or masked) and no response of an earlier Init is still being sent (its buf is cleared here):
     * enable the receive interrupt only after MbRtu_Init returned MBRTU_OK. To restart a running slave, stop the port
     * first (receive interrupt off, transmission ended, RS-485 driver off), then call MbRtu_Init from the main loop.
     * From inside MbRtu_Poll of the same slave (a map callback, send, lock, tx_abort, clock_us) it returns
     * MBRTU_ERR_STATE and changes nothing: MbRtu_Poll would go on with the cleared buffers and configuration. The slave
     * may be uninitialised memory (any storage). */
    MbRtu_Status MbRtu_Init(MbRtu_Slave *s, const MbRtu_Config *cfg);

    /* Receive side, interrupt context allowed: one character / one character with a line error, t_us its time stamp. */
    void MbRtu_RxByte(MbRtu_Slave *s, uint8_t b, uint32_t t_us);
    void MbRtu_RxError(MbRtu_Slave *s, uint32_t t_us);

    /* Main loop: ends a response whose MbRtu_TxDone is overdue (TX watchdog, MBRTU-005), takes a frame once t3.5 of
     * silence has passed at now_us, runs the map callbacks and starts the response through cfg.send unless it is past
     * cfg.reply_deadline_us (MBRTU-006). Returns 1 when a response was started, otherwise 0. */
    int MbRtu_Poll(MbRtu_Slave *s, uint32_t now_us);

    /* Port: the last character of the response has left the line (UART TC); receiving resumes. Interrupt context
     * allowed; may also be called from inside cfg.send (a blocking port). After the TX watchdog ended the response it
     * has no effect (receiving already). */
    void MbRtu_TxDone(MbRtu_Slave *s);

    /* Counters; NULL for a NULL slave. */
    const MbRtu_Stats *MbRtu_GetStats(const MbRtu_Slave *s);

    /* Modbus CRC-16 (polynomial 0xA001 reflected, initial 0xFFFF); sent low byte first. */
    uint16_t MbRtu_Crc16(const uint8_t *p, uint16_t n);

    /* Compares the header the caller sees with the mbrtu_slave.c binary: version (MB_VERSION of mb_pdu.h, one version
     * for the library) and the size of MbRtu_Slave and MbRtu_Config (MBTCP-044). Not called directly:
     * MBRTU_CHECK_COMPAT() passes the header side. Returns MBRTU_OK or MBRTU_ERR_COMPAT (do not use the slave then,
     * report it visibly, rebuild with the same headers). */
    MbRtu_Status MbRtu_CheckCompat(uint32_t header_version, uint32_t slave_size, uint32_t config_size);

/* once at start-up, next to MB_CHECK_COMPAT() */
#define MBRTU_CHECK_COMPAT()                                                                                           \
    MbRtu_CheckCompat(MB_VERSION, (uint32_t)sizeof(MbRtu_Slave), (uint32_t)sizeof(MbRtu_Config))

#ifdef __cplusplus
}
#endif

#endif /* MBRTU_SLAVE_H */
