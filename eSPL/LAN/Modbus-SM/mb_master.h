/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Autometry (LICENSE at the repository root) */
/* Modbus master / client application layer (request PDU builder and response PDU checker), transport and family
 * independent: no lwIP, SPL or device header. Part of Autometry Modbus-SM (slave + master); the version is MB_VERSION_*
 * of mb_pdu.h. Transports: mbrtu_master.c (serial line), mbtcp_client.c (lwIP raw TCP).
 * Reference: MODBUS Application Protocol Specification V1.1b3 (modbus.org, 2012-04-26), sections 6 and 7.
 *
 * Usage: the application describes one transaction in an MbM_Request (the MbM_Req* helpers fill it) and hands it to a
 * transport. The transport builds the request PDU with MbM_Build, sends it, and checks the response PDU with MbM_Parse.
 *
 * Function codes: 0x01 0x02 0x03 0x04 0x05 0x06 0x0F 0x10 0x16 0x17 0x18 directly; any other request (0x14 / 0x15 file
 * record, 0x2B / 0x0E device identification, vendor codes) as a raw PDU (MbM_ReqRaw): the layer checks only the
 * function code and the exception form of the response and hands the response PDU over as it is.
 *
 * Rules (the slave's lessons applied, README "Master"):
 *   - A request is checked before anything is sent: quantity limits of the specification, address + quantity within
 *     0..65535, the data pointers. A request the slave would have to reject is refused here (MBM_ERR_PARAM), it never
 *     reaches the line.
 *   - A response is checked completely before any output is written: function code, byte count against the request,
 *     PDU length, the echo of a write. A response that disagrees in any byte is MBM_ERR_RESPONSE and the output
 *     buffers stay untouched; it is never "repaired" into a success (README "Errors stay visible").
 *   - An exception response must be exactly 2 bytes, function code + 0x80 and a code 1..255; anything else is
 *     MBM_ERR_RESPONSE.
 *   - Bits are packed LSB first, registers in host order (the same as Mb_Map); the padding bits of the last byte of a
 *     coil / input read are cleared in the output (the specification sends zeros there; they are not data).
 *
 * Concurrency: no state; reentrant. Memory: no heap; MbM_Request about 48 bytes (Cortex-M). */
#ifndef MB_MASTER_H
#define MB_MASTER_H

#include <stdint.h>
#include "mb_pdu.h"

#ifdef __cplusplus
extern "C"
{
#endif

    /* Results of the master transports (MbRtuM_*, MbTcpC_*) and of MbM_Parse. Appended only (MB_VERSION). */
    typedef enum
    {
        MBM_OK = 0,        /* normal response, outputs written */
        MBM_EXCEPTION,     /* exception response, its code in *exception; outputs untouched */
        MBM_ERR_PARAM,     /* request not valid (MbM_Build 0), NULL pointer, configuration error */
        MBM_ERR_BUSY,      /* a transaction is running: one at a time per master / client object */
        MBM_ERR_STATE,     /* call not allowed now: Init / Connect / Close from a callback of the same object, Submit
                              on a client that is not connected / connecting */
        MBM_ERR_TIMEOUT,   /* no response within the response timeout; a write may or may not have been executed */
        MBM_ERR_FRAME,     /* RTU: only unusable frames (CRC, line error, short, other address) before the timeout */
        MBM_ERR_RESPONSE,  /* a response for this request (address / transaction id right) that disagrees with it */
        MBM_ERR_TX,        /* request not sent / not finished: RTU line never quiet or TX watchdog; TCP not queued */
        MBM_ERR_CONN,      /* TCP: connection lost or closed while the transaction ran (outcome unknown once sent) */
        MBM_ERR_CONNECT,   /* TCP: connection could not be set up (refused, timeout) */
        MBM_ERR_ABORTED,   /* ended by the application (MbRtuM_Abort, MbTcpC_Close) */
        MBM_ERR_COMPAT,    /* *_CheckCompat: header and binary differ (version or size) */
        MBM_ERR_LAYOUT     /* MbTcpC_Init: caller built with another MbTcpC_Client layout (MBTCPC_RX_BUF, sizeof) */
    } MbM_Result;

    /* One transaction. Fill it with an MbM_Req* helper (they clear the struct first); the transport copies the struct at
     * submit time, the buffers it points to must stay valid until the transaction completes. */
    typedef struct
    {
        uint8_t fc;           /* function code; for a raw request raw[0] */
        uint16_t addr;        /* first address: read (0x01..0x04, read part of 0x17, 0x18 FIFO pointer) or write
                                 (0x05, 0x06, 0x0F, 0x10, 0x16) */
        uint16_t count;       /* quantity: read (0x01..0x04, 0x17) or write (0x0F, 0x10) */
        uint16_t waddr;       /* 0x17: first write address */
        uint16_t wcount;      /* 0x17: write quantity */
        uint16_t value;       /* 0x05: 0 = OFF, other = ON; 0x06: register value; 0x16: AND mask */
        uint16_t or_mask;     /* 0x16: OR mask */
        const uint8_t *wbits; /* 0x0F: (count + 7) / 8 bytes, LSB first; bits past count are sent as 0 */
        const uint16_t *wregs; /* 0x10: count registers; 0x17: wcount registers */
        uint8_t *rbits;       /* 0x01 / 0x02: (count + 7) / 8 bytes */
        uint16_t *rregs;      /* 0x03 / 0x04 / 0x17: count registers; 0x18: MB_MAX_FIFO_COUNT registers */
        uint16_t *rcount;     /* 0x18: number of FIFO values received; raw: response PDU length */
        const uint8_t *raw;   /* raw request PDU (function code first), NULL for the codes above */
        uint16_t raw_len;     /* 1..MB_PDU_MAX */
        uint8_t *raw_rsp;     /* raw: MB_PDU_MAX bytes for the response PDU (function code first) */
    } MbM_Request;

    /* Helpers: clear r and fill it for one function code. Out-of-range values are not checked here; the transport's
     * submit refuses them (MBM_ERR_PARAM). */
    void MbM_ReqReadCoils(MbM_Request *r, uint16_t addr, uint16_t count, uint8_t *out);
    void MbM_ReqReadDiscreteInputs(MbM_Request *r, uint16_t addr, uint16_t count, uint8_t *out);
    void MbM_ReqReadHoldingRegisters(MbM_Request *r, uint16_t addr, uint16_t count, uint16_t *out);
    void MbM_ReqReadInputRegisters(MbM_Request *r, uint16_t addr, uint16_t count, uint16_t *out);
    void MbM_ReqWriteSingleCoil(MbM_Request *r, uint16_t addr, int on);
    void MbM_ReqWriteSingleRegister(MbM_Request *r, uint16_t addr, uint16_t value);
    void MbM_ReqWriteMultipleCoils(MbM_Request *r, uint16_t addr, uint16_t count, const uint8_t *in);
    void MbM_ReqWriteMultipleRegisters(MbM_Request *r, uint16_t addr, uint16_t count, const uint16_t *in);
    void MbM_ReqMaskWriteRegister(MbM_Request *r, uint16_t addr, uint16_t and_mask, uint16_t or_mask);
    void MbM_ReqReadWriteRegisters(MbM_Request *r, uint16_t raddr, uint16_t rcount, uint16_t *out, uint16_t waddr,
                                   uint16_t wcount, const uint16_t *in);
    /* out: MB_MAX_FIFO_COUNT registers, *count the number received */
    void MbM_ReqReadFifoQueue(MbM_Request *r, uint16_t addr, uint16_t *count, uint16_t *out);
    /* req: request PDU (function code 0x01..0x7F first, length 1..MB_PDU_MAX); rsp: MB_PDU_MAX bytes; *rsp_len the
     * length of the response PDU (a normal response only; an exception is reported as MBM_EXCEPTION) */
    void MbM_ReqRaw(MbM_Request *r, const uint8_t *req, uint16_t req_len, uint8_t *rsp, uint16_t *rsp_len);

    /* Builds the request PDU of r into pdu (MB_PDU_MAX bytes). Returns its length, or 0 when r is not valid: NULL, a
     * quantity outside the specification's range (0x01/0x02 1..2000, 0x03/0x04 1..125, 0x0F 1..1968, 0x10 1..123, 0x17
     * read 1..125 / write 1..121), address + quantity past 65536, a missing data pointer, a function code without a
     * builder (use MbM_ReqRaw), a raw request with length 0, over MB_PDU_MAX, function code 0 or 0x80..0xFF, or a length
     * that disagrees with its own byte count (Mb_PduLengthOk). */
    uint16_t MbM_Build(const MbM_Request *r, uint8_t *pdu);

    /* 1 when r may be sent to address 0 (broadcast, executed by every slave without a response): a write, 0x05 0x06
     * 0x0F 0x10 0x15 0x16 (the codes mbrtu_slave.c executes as a broadcast, MBRTU-003); 0 otherwise. */
    int MbM_BroadcastOk(const MbM_Request *r);

    /* Checks the response PDU rsp / rsp_len against the request r and its PDU req / req_len (as MbM_Build made it).
     * MBM_OK: outputs written (rbits / rregs / rcount / raw_rsp). MBM_EXCEPTION: *exception set (1..255), outputs
     * untouched. MBM_ERR_RESPONSE: anything else (other function code, wrong byte count or length, a write echo that
     * differs, exception response not 2 bytes or code 0), outputs untouched. MBM_ERR_PARAM for NULL pointers.
     * exception may be NULL. */
    MbM_Result MbM_Parse(const MbM_Request *r, const uint8_t *req, uint16_t req_len, const uint8_t *rsp,
                         uint16_t rsp_len, uint8_t *exception);

    /* Short fixed English name of a result ("OK", "TIMEOUT", ...) for logs; "?" for an unknown value. */
    const char *MbM_ResultName(MbM_Result res);

#ifdef __cplusplus
}
#endif

#endif /* MB_MASTER_H */
