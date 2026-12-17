/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Autometry (LICENSE at the repository root) */
/* Modbus master application layer, see mb_master.h. */
#include <string.h>
#include "mb_master.h"

static void Put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFFU);
}

static uint16_t Get16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

/* quantity 1..max and addr + quantity <= 65536 */
static int Range_Ok(uint16_t addr, uint16_t count, uint16_t max)
{
    return (count != 0U) && (count <= max) && (((uint32_t)addr + count) <= 0x10000UL);
}

static void Req_Clear(MbM_Request *r, uint8_t fc)
{
    (void)memset(r, 0, sizeof(*r));
    r->fc = fc;
}

void MbM_ReqReadCoils(MbM_Request *r, uint16_t addr, uint16_t count, uint8_t *out)
{
    Req_Clear(r, MB_FC_READ_COILS);
    r->addr = addr;
    r->count = count;
    r->rbits = out;
}

void MbM_ReqReadDiscreteInputs(MbM_Request *r, uint16_t addr, uint16_t count, uint8_t *out)
{
    Req_Clear(r, MB_FC_READ_DISCRETE_INPUTS);
    r->addr = addr;
    r->count = count;
    r->rbits = out;
}

void MbM_ReqReadHoldingRegisters(MbM_Request *r, uint16_t addr, uint16_t count, uint16_t *out)
{
    Req_Clear(r, MB_FC_READ_HOLDING_REGISTERS);
    r->addr = addr;
    r->count = count;
    r->rregs = out;
}

void MbM_ReqReadInputRegisters(MbM_Request *r, uint16_t addr, uint16_t count, uint16_t *out)
{
    Req_Clear(r, MB_FC_READ_INPUT_REGISTERS);
    r->addr = addr;
    r->count = count;
    r->rregs = out;
}

void MbM_ReqWriteSingleCoil(MbM_Request *r, uint16_t addr, int on)
{
    Req_Clear(r, MB_FC_WRITE_SINGLE_COIL);
    r->addr = addr;
    r->value = (on != 0) ? 1U : 0U;
}

void MbM_ReqWriteSingleRegister(MbM_Request *r, uint16_t addr, uint16_t value)
{
    Req_Clear(r, MB_FC_WRITE_SINGLE_REGISTER);
    r->addr = addr;
    r->value = value;
}

void MbM_ReqWriteMultipleCoils(MbM_Request *r, uint16_t addr, uint16_t count, const uint8_t *in)
{
    Req_Clear(r, MB_FC_WRITE_MULTIPLE_COILS);
    r->addr = addr;
    r->count = count;
    r->wbits = in;
}

void MbM_ReqWriteMultipleRegisters(MbM_Request *r, uint16_t addr, uint16_t count, const uint16_t *in)
{
    Req_Clear(r, MB_FC_WRITE_MULTIPLE_REGISTERS);
    r->addr = addr;
    r->count = count;
    r->wregs = in;
}

void MbM_ReqMaskWriteRegister(MbM_Request *r, uint16_t addr, uint16_t and_mask, uint16_t or_mask)
{
    Req_Clear(r, MB_FC_MASK_WRITE_REGISTER);
    r->addr = addr;
    r->value = and_mask;
    r->or_mask = or_mask;
}

void MbM_ReqReadWriteRegisters(MbM_Request *r, uint16_t raddr, uint16_t rcount, uint16_t *out, uint16_t waddr,
                               uint16_t wcount, const uint16_t *in)
{
    Req_Clear(r, MB_FC_READ_WRITE_MULTIPLE_REGISTERS);
    r->addr = raddr;
    r->count = rcount;
    r->rregs = out;
    r->waddr = waddr;
    r->wcount = wcount;
    r->wregs = in;
}

void MbM_ReqReadFifoQueue(MbM_Request *r, uint16_t addr, uint16_t *count, uint16_t *out)
{
    Req_Clear(r, MB_FC_READ_FIFO_QUEUE);
    r->addr = addr;
    r->rcount = count;
    r->rregs = out;
}

void MbM_ReqRaw(MbM_Request *r, const uint8_t *req, uint16_t req_len, uint8_t *rsp, uint16_t *rsp_len)
{
    Req_Clear(r, ((req != NULL) && (req_len != 0U)) ? req[0] : 0U);
    r->raw = req;
    r->raw_len = req_len;
    r->raw_rsp = rsp;
    r->rcount = rsp_len;
}

static uint16_t Build_Regs(uint8_t *pdu, uint16_t at, const uint16_t *in, uint16_t n)
{
    uint16_t i;

    for (i = 0U; i < n; i++)
    {
        Put16(&pdu[at + (2U * i)], in[i]);
    }
    return (uint16_t)(at + (2U * n));
}

uint16_t MbM_Build(const MbM_Request *r, uint8_t *pdu)
{
    uint16_t n;

    if ((r == NULL) || (pdu == NULL))
    {
        return 0U;
    }
    if (r->raw != NULL)
    {
        /* RATIONALE: a raw request goes out as the application built it, but a function code that is an exception code
         * (0x80..0xFF) or 0 could not be told apart from an answer, and a length that disagrees with its own byte count
         * would make the slave answer 0x03 or (TCP) close the connection (MBTCP-009): refused before the line. */
        if ((r->raw_len == 0U) || (r->raw_len > MB_PDU_MAX) || (r->raw[0] == 0U) || ((r->raw[0] & 0x80U) != 0U) ||
            (r->raw_rsp == NULL) || (r->rcount == NULL) || (Mb_PduLengthOk(r->raw, r->raw_len) == 0))
        {
            return 0U;
        }
        (void)memcpy(pdu, r->raw, r->raw_len);
        return r->raw_len;
    }
    pdu[0] = r->fc;
    switch (r->fc)
    {
    case MB_FC_READ_COILS:
    case MB_FC_READ_DISCRETE_INPUTS:
        if (!Range_Ok(r->addr, r->count, MB_MAX_READ_BITS) || (r->rbits == NULL))
        {
            return 0U;
        }
        Put16(&pdu[1], r->addr);
        Put16(&pdu[3], r->count);
        return 5U;
    case MB_FC_READ_HOLDING_REGISTERS:
    case MB_FC_READ_INPUT_REGISTERS:
        if (!Range_Ok(r->addr, r->count, MB_MAX_READ_REGS) || (r->rregs == NULL))
        {
            return 0U;
        }
        Put16(&pdu[1], r->addr);
        Put16(&pdu[3], r->count);
        return 5U;
    case MB_FC_WRITE_SINGLE_COIL:
        Put16(&pdu[1], r->addr);
        Put16(&pdu[3], (r->value != 0U) ? 0xFF00U : 0x0000U);
        return 5U;
    case MB_FC_WRITE_SINGLE_REGISTER:
        Put16(&pdu[1], r->addr);
        Put16(&pdu[3], r->value);
        return 5U;
    case MB_FC_WRITE_MULTIPLE_COILS:
        if (!Range_Ok(r->addr, r->count, MB_MAX_WRITE_BITS) || (r->wbits == NULL))
        {
            return 0U;
        }
        n = (uint16_t)((r->count + 7U) / 8U);
        Put16(&pdu[1], r->addr);
        Put16(&pdu[3], r->count);
        pdu[5] = (uint8_t)n;
        (void)memcpy(&pdu[6], r->wbits, n);
        if ((r->count & 7U) != 0U)
        {
            /* bits past count go out as 0 (specification 6.11) */
            pdu[5U + n] = (uint8_t)(pdu[5U + n] & (uint8_t)((1U << (r->count & 7U)) - 1U));
        }
        return (uint16_t)(6U + n);
    case MB_FC_WRITE_MULTIPLE_REGISTERS:
        if (!Range_Ok(r->addr, r->count, MB_MAX_WRITE_REGS) || (r->wregs == NULL))
        {
            return 0U;
        }
        Put16(&pdu[1], r->addr);
        Put16(&pdu[3], r->count);
        pdu[5] = (uint8_t)(2U * r->count);
        return Build_Regs(pdu, 6U, r->wregs, r->count);
    case MB_FC_MASK_WRITE_REGISTER:
        Put16(&pdu[1], r->addr);
        Put16(&pdu[3], r->value);
        Put16(&pdu[5], r->or_mask);
        return 7U;
    case MB_FC_READ_WRITE_MULTIPLE_REGISTERS:
        if (!Range_Ok(r->addr, r->count, MB_MAX_READ_REGS) || !Range_Ok(r->waddr, r->wcount, MB_MAX_RW_WRITE_REGS) ||
            (r->rregs == NULL) || (r->wregs == NULL))
        {
            return 0U;
        }
        Put16(&pdu[1], r->addr);
        Put16(&pdu[3], r->count);
        Put16(&pdu[5], r->waddr);
        Put16(&pdu[7], r->wcount);
        pdu[9] = (uint8_t)(2U * r->wcount);
        return Build_Regs(pdu, 10U, r->wregs, r->wcount);
    case MB_FC_READ_FIFO_QUEUE:
        if ((r->rregs == NULL) || (r->rcount == NULL))
        {
            return 0U;
        }
        Put16(&pdu[1], r->addr);
        return 3U;
    default:
        return 0U; /* no builder: MbM_ReqRaw */
    }
}

int MbM_BroadcastOk(const MbM_Request *r)
{
    uint8_t fc;

    if (r == NULL)
    {
        return 0;
    }
    fc = (r->raw != NULL) ? ((r->raw_len != 0U) ? r->raw[0] : 0U) : r->fc;
    return (fc == 0x05U) || (fc == 0x06U) || (fc == 0x0FU) || (fc == 0x10U) || (fc == 0x15U) || (fc == 0x16U);
}

static void Copy_Regs(uint16_t *out, const uint8_t *p, uint16_t n)
{
    uint16_t i;

    for (i = 0U; i < n; i++)
    {
        out[i] = Get16(&p[2U * i]);
    }
}

MbM_Result MbM_Parse(const MbM_Request *r, const uint8_t *req, uint16_t req_len, const uint8_t *rsp,
                     uint16_t rsp_len, uint8_t *exception)
{
    uint8_t fc;
    uint16_t n;
    uint16_t q;

    if ((r == NULL) || (req == NULL) || (rsp == NULL) || (req_len == 0U))
    {
        return MBM_ERR_PARAM;
    }
    fc = req[0];
    if ((rsp_len == 0U) || (rsp_len > MB_PDU_MAX))
    {
        return MBM_ERR_RESPONSE;
    }
    if (rsp[0] == (uint8_t)(fc | 0x80U))
    {
        /* RATIONALE: an exception response is exactly function code + 0x80 and one code (specification 7); a longer
         * or shorter one, or code 0 (not an exception), is a broken response and is not reported as an exception */
        if ((rsp_len != 2U) || (rsp[1] == 0U))
        {
            return MBM_ERR_RESPONSE;
        }
        if (exception != NULL)
        {
            *exception = rsp[1];
        }
        return MBM_EXCEPTION;
    }
    if (rsp[0] != fc)
    {
        return MBM_ERR_RESPONSE;
    }
    if (r->raw != NULL)
    {
        if (r->raw_rsp == NULL || r->rcount == NULL)
        {
            return MBM_ERR_PARAM;
        }
        (void)memcpy(r->raw_rsp, rsp, rsp_len);
        *r->rcount = rsp_len;
        return MBM_OK;
    }
    switch (fc)
    {
    case MB_FC_READ_COILS:
    case MB_FC_READ_DISCRETE_INPUTS:
        n = (uint16_t)((r->count + 7U) / 8U);
        if ((rsp_len != (uint16_t)(2U + n)) || (rsp[1] != n) || (r->rbits == NULL))
        {
            return MBM_ERR_RESPONSE;
        }
        (void)memcpy(r->rbits, &rsp[2], n);
        if ((r->count & 7U) != 0U)
        {
            r->rbits[n - 1U] = (uint8_t)(r->rbits[n - 1U] & (uint8_t)((1U << (r->count & 7U)) - 1U));
        }
        return MBM_OK;
    case MB_FC_READ_HOLDING_REGISTERS:
    case MB_FC_READ_INPUT_REGISTERS:
    case MB_FC_READ_WRITE_MULTIPLE_REGISTERS:
        n = (uint16_t)(2U * r->count);
        if ((rsp_len != (uint16_t)(2U + n)) || (rsp[1] != n) || (r->rregs == NULL))
        {
            return MBM_ERR_RESPONSE;
        }
        Copy_Regs(r->rregs, &rsp[2], r->count);
        return MBM_OK;
    case MB_FC_WRITE_SINGLE_COIL:
    case MB_FC_WRITE_SINGLE_REGISTER:
    case MB_FC_MASK_WRITE_REGISTER:
        /* the response echoes the whole request */
        if ((rsp_len != req_len) || (memcmp(rsp, req, req_len) != 0))
        {
            return MBM_ERR_RESPONSE;
        }
        return MBM_OK;
    case MB_FC_WRITE_MULTIPLE_COILS:
    case MB_FC_WRITE_MULTIPLE_REGISTERS:
        /* the response echoes function code, address and quantity */
        if ((rsp_len != 5U) || (req_len < 5U) || (memcmp(rsp, req, 5U) != 0))
        {
            return MBM_ERR_RESPONSE;
        }
        return MBM_OK;
    case MB_FC_READ_FIFO_QUEUE:
        /* fc, byte count (2), FIFO count (2), values: byte count = 2 + 2 x FIFO count, FIFO count <= 31 */
        if ((rsp_len < 5U) || (r->rregs == NULL) || (r->rcount == NULL))
        {
            return MBM_ERR_RESPONSE;
        }
        n = Get16(&rsp[1]);
        q = Get16(&rsp[3]);
        if ((q > MB_MAX_FIFO_COUNT) || (n != (uint16_t)(2U + (2U * q))) || (rsp_len != (uint16_t)(3U + n)))
        {
            return MBM_ERR_RESPONSE;
        }
        Copy_Regs(r->rregs, &rsp[5], q);
        *r->rcount = q;
        return MBM_OK;
    default:
        return MBM_ERR_RESPONSE; /* MbM_Build makes no such request */
    }
}

const char *MbM_ResultName(MbM_Result res)
{
    static const char *const names[] = {"OK",       "EXCEPTION", "PARAM",   "BUSY",    "STATE",
                                        "TIMEOUT",  "FRAME",     "RESPONSE", "TX",      "CONN",
                                        "CONNECT",  "ABORTED",   "COMPAT",   "LAYOUT"};

    if (((unsigned)res) < (sizeof(names) / sizeof(names[0])))
    {
        return names[(unsigned)res];
    }
    return "?";
}
