/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Autometry (LICENSE at the repository root) */
/* Modbus application layer (PDU); behaviour and rules in mb_pdu.h. */
#include <string.h>
#include "mb_pdu.h"

/* RATIONALE (MBTCP-048): every quantity limit sizes a local array here and the longest request or response it allows
 * must fit the MB_PDU_MAX bytes of rsp (the caller's buffer) and of the request; a changed limit must not build. The
 * byte count fields are one byte. */
#if ((2U + (MB_MAX_READ_BITS + 7U) / 8U) > MB_PDU_MAX) || (((MB_MAX_READ_BITS + 7U) / 8U) > 255U)
#error "mb_pdu: MB_MAX_READ_BITS response does not fit MB_PDU_MAX (MBTCP-048)"
#endif
#if ((2U + 2U * MB_MAX_READ_REGS) > MB_PDU_MAX) || ((2U * MB_MAX_READ_REGS) > 255U)
#error "mb_pdu: MB_MAX_READ_REGS response does not fit MB_PDU_MAX (MBTCP-048)"
#endif
#if ((6U + (MB_MAX_WRITE_BITS + 7U) / 8U) > MB_PDU_MAX)
#error "mb_pdu: MB_MAX_WRITE_BITS request does not fit MB_PDU_MAX (MBTCP-048)"
#endif
#if ((6U + 2U * MB_MAX_WRITE_REGS) > MB_PDU_MAX)
#error "mb_pdu: MB_MAX_WRITE_REGS request does not fit MB_PDU_MAX (MBTCP-048)"
#endif
#if ((10U + 2U * MB_MAX_RW_WRITE_REGS) > MB_PDU_MAX)
#error "mb_pdu: MB_MAX_RW_WRITE_REGS request does not fit MB_PDU_MAX (MBTCP-048)"
#endif
#if ((4U + 2U * MB_MAX_FILE_READ_REGS) > MB_PDU_MAX)
#error "mb_pdu: MB_MAX_FILE_READ_REGS response does not fit MB_PDU_MAX (MBTCP-048)"
#endif
#if ((9U + 2U * MB_MAX_FILE_WRITE_REGS) > MB_PDU_MAX)
#error "mb_pdu: MB_MAX_FILE_WRITE_REGS request does not fit MB_PDU_MAX (MBTCP-048)"
#endif
#if ((5U + 2U * MB_MAX_FIFO_COUNT) > MB_PDU_MAX)
#error "mb_pdu: MB_MAX_FIFO_COUNT response does not fit MB_PDU_MAX (MBTCP-048)"
#endif
#if ((7U + 2U + MB_DEVID_OBJECT_MAX) > MB_PDU_MAX)
#error "mb_pdu: MB_DEVID_OBJECT_MAX response does not fit MB_PDU_MAX (MBTCP-048)"
#endif

/* Size hint only (same rule as eSPL/Common/Inc/spl_compiler.h SPL_NOINLINE, kept local: this file needs no eSPL
 * header). GCC, clang and Keil AC6 accept the GNU attribute; on another compiler the macro is empty and only the
 * stack separation of ReadWriteRegsOne is lost. */
#if defined(__GNUC__) || defined(__clang__) || defined(__ARMCC_VERSION)
#define MB_NOINLINE __attribute__((noinline))
#else
#define MB_NOINLINE
#endif

static uint16_t Get16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static void Put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFFU);
}

/* exception codes of the specification (7): 0x01..0x06, 0x08, 0x0A, 0x0B */
static int ExceptionValid(uint8_t code)
{
    return ((code >= MB_EX_ILLEGAL_FUNCTION) && (code <= MB_EX_SERVER_DEVICE_BUSY)) ||
           (code == MB_EX_MEMORY_PARITY_ERROR) ||
           (code == MB_EX_GATEWAY_PATH_UNAVAILABLE) || (code == MB_EX_GATEWAY_TARGET_FAILED);
}

/* RATIONALE (MBTCP-005): the codes of this layer are always valid; a code an application callback returned outside the
 * specification's set is an application error and goes out as 0x04 SERVER DEVICE FAILURE, never as a non-standard
 * value the client cannot interpret. */
static uint16_t Exception(uint8_t fc, uint8_t code, uint8_t *rsp)
{
    rsp[0] = (uint8_t)(fc | 0x80U);
    rsp[1] = ExceptionValid(code) ? code : MB_EX_SERVER_DEVICE_FAILURE;
    return 2U;
}

/* RATIONALE: the specification treats "start address + quantity beyond 0xFFFF" as an illegal data address (6.1 .. 6.12
 * state diagrams); the sum is formed in 32 bits so it cannot wrap */
static int RangeOk(uint16_t addr, uint16_t count)
{
    return ((uint32_t)addr + (uint32_t)count) <= 0x10000UL;
}

/* 0x01 / 0x02 */
static uint16_t ReadBits(uint8_t fc, uint8_t (*cb)(void *, uint16_t, uint16_t, uint8_t *), void *ctx,
                         const uint8_t *req, uint16_t len, uint8_t *rsp)
{
    uint16_t addr;
    uint16_t qty;
    uint16_t nbytes;
    uint8_t ex;

    if (cb == NULL)
    {
        return Exception(fc, MB_EX_ILLEGAL_FUNCTION, rsp);
    }
    if (len != 5U)
    {
        return Exception(fc, MB_EX_ILLEGAL_DATA_VALUE, rsp);
    }
    addr = Get16(&req[1]);
    qty = Get16(&req[3]);
    if ((qty == 0U) || (qty > MB_MAX_READ_BITS))
    {
        return Exception(fc, MB_EX_ILLEGAL_DATA_VALUE, rsp);
    }
    if (!RangeOk(addr, qty))
    {
        return Exception(fc, MB_EX_ILLEGAL_DATA_ADDRESS, rsp);
    }
    nbytes = (uint16_t)((qty + 7U) / 8U);
    (void)memset(&rsp[2], 0, nbytes);
    ex = cb(ctx, addr, qty, &rsp[2]);
    if (ex != MB_EX_NONE)
    {
        return Exception(fc, ex, rsp);
    }
    /* padding bits of the last byte are 0 on the wire even if the callback set them */
    if ((qty & 7U) != 0U)
    {
        rsp[2U + nbytes - 1U] &= (uint8_t)((1U << (qty & 7U)) - 1U);
    }
    rsp[0] = fc;
    rsp[1] = (uint8_t)nbytes;
    return (uint16_t)(2U + nbytes);
}

/* 0x03 / 0x04 */
static uint16_t ReadRegs(uint8_t fc, uint8_t (*cb)(void *, uint16_t, uint16_t, uint16_t *), void *ctx,
                         const uint8_t *req, uint16_t len, uint8_t *rsp)
{
    uint16_t regs[MB_MAX_READ_REGS];
    uint16_t addr;
    uint16_t qty;
    uint16_t i;
    uint8_t ex;

    if (cb == NULL)
    {
        return Exception(fc, MB_EX_ILLEGAL_FUNCTION, rsp);
    }
    if (len != 5U)
    {
        return Exception(fc, MB_EX_ILLEGAL_DATA_VALUE, rsp);
    }
    addr = Get16(&req[1]);
    qty = Get16(&req[3]);
    if ((qty == 0U) || (qty > MB_MAX_READ_REGS))
    {
        return Exception(fc, MB_EX_ILLEGAL_DATA_VALUE, rsp);
    }
    if (!RangeOk(addr, qty))
    {
        return Exception(fc, MB_EX_ILLEGAL_DATA_ADDRESS, rsp);
    }
    /* MBTCP-045: only the qty registers the callback owns (they are all that is sent); clearing the whole 250-byte
     * array cost about 6 % of a 1-register request (M467 statistical profile, 2026-12-07) */
    (void)memset(regs, 0, (size_t)qty * 2U);
    ex = cb(ctx, addr, qty, regs);
    if (ex != MB_EX_NONE)
    {
        return Exception(fc, ex, rsp);
    }
    rsp[0] = fc;
    rsp[1] = (uint8_t)(qty * 2U);
    for (i = 0U; i < qty; i++)
    {
        Put16(&rsp[2U + 2U * i], regs[i]);
    }
    return (uint16_t)(2U + 2U * qty);
}

/* 0x05 */
static uint16_t WriteSingleCoil(const Mb_Map *m, const uint8_t *req, uint16_t len, uint8_t *rsp)
{
    const uint8_t fc = MB_FC_WRITE_SINGLE_COIL;
    uint16_t val;
    uint8_t bit;
    uint8_t ex;

    if (m->write_coils == NULL)
    {
        return Exception(fc, MB_EX_ILLEGAL_FUNCTION, rsp);
    }
    if (len != 5U)
    {
        return Exception(fc, MB_EX_ILLEGAL_DATA_VALUE, rsp);
    }
    val = Get16(&req[3]);
    if ((val != 0x0000U) && (val != 0xFF00U))
    {
        return Exception(fc, MB_EX_ILLEGAL_DATA_VALUE, rsp);
    }
    bit = (val == 0xFF00U) ? 1U : 0U;
    ex = m->write_coils(m->ctx, Get16(&req[1]), 1U, &bit);
    if (ex != MB_EX_NONE)
    {
        return Exception(fc, ex, rsp);
    }
    (void)memcpy(rsp, req, 5U); /* normal response = echo of the request */
    return 5U;
}

/* 0x06 */
static uint16_t WriteSingleReg(const Mb_Map *m, const uint8_t *req, uint16_t len, uint8_t *rsp)
{
    const uint8_t fc = MB_FC_WRITE_SINGLE_REGISTER;
    uint16_t val;
    uint8_t ex;

    if (m->write_holding_registers == NULL)
    {
        return Exception(fc, MB_EX_ILLEGAL_FUNCTION, rsp);
    }
    if (len != 5U)
    {
        return Exception(fc, MB_EX_ILLEGAL_DATA_VALUE, rsp);
    }
    val = Get16(&req[3]);
    ex = m->write_holding_registers(m->ctx, Get16(&req[1]), 1U, &val);
    if (ex != MB_EX_NONE)
    {
        return Exception(fc, ex, rsp);
    }
    (void)memcpy(rsp, req, 5U);
    return 5U;
}

/* 0x0F */
static uint16_t WriteMultipleCoils(const Mb_Map *m, const uint8_t *req, uint16_t len, uint8_t *rsp)
{
    const uint8_t fc = MB_FC_WRITE_MULTIPLE_COILS;
    uint8_t bits[(MB_MAX_WRITE_BITS + 7U) / 8U];
    uint16_t addr;
    uint16_t qty;
    uint16_t nbytes;
    uint8_t ex;

    if (m->write_coils == NULL)
    {
        return Exception(fc, MB_EX_ILLEGAL_FUNCTION, rsp);
    }
    if (len < 6U)
    {
        return Exception(fc, MB_EX_ILLEGAL_DATA_VALUE, rsp);
    }
    addr = Get16(&req[1]);
    qty = Get16(&req[3]);
    nbytes = (uint16_t)((qty + 7U) / 8U);
    if ((qty == 0U) || (qty > MB_MAX_WRITE_BITS) || (req[5] != nbytes) || (len != (uint16_t)(6U + nbytes)))
    {
        return Exception(fc, MB_EX_ILLEGAL_DATA_VALUE, rsp);
    }
    if (!RangeOk(addr, qty))
    {
        return Exception(fc, MB_EX_ILLEGAL_DATA_ADDRESS, rsp);
    }
    (void)memcpy(bits, &req[6], nbytes);
    if ((qty & 7U) != 0U)
    {
        bits[nbytes - 1U] &= (uint8_t)((1U << (qty & 7U)) - 1U);
    }
    ex = m->write_coils(m->ctx, addr, qty, bits);
    if (ex != MB_EX_NONE)
    {
        return Exception(fc, ex, rsp);
    }
    (void)memcpy(rsp, req, 5U); /* function code, address, quantity */
    return 5U;
}

/* 0x10 */
static uint16_t WriteMultipleRegs(const Mb_Map *m, const uint8_t *req, uint16_t len, uint8_t *rsp)
{
    const uint8_t fc = MB_FC_WRITE_MULTIPLE_REGISTERS;
    uint16_t regs[MB_MAX_WRITE_REGS];
    uint16_t addr;
    uint16_t qty;
    uint16_t i;
    uint8_t ex;

    if (m->write_holding_registers == NULL)
    {
        return Exception(fc, MB_EX_ILLEGAL_FUNCTION, rsp);
    }
    if (len < 6U)
    {
        return Exception(fc, MB_EX_ILLEGAL_DATA_VALUE, rsp);
    }
    addr = Get16(&req[1]);
    qty = Get16(&req[3]);
    if ((qty == 0U) || (qty > MB_MAX_WRITE_REGS) || (req[5] != (uint8_t)(qty * 2U)) ||
        (len != (uint16_t)(6U + qty * 2U)))
    {
        return Exception(fc, MB_EX_ILLEGAL_DATA_VALUE, rsp);
    }
    if (!RangeOk(addr, qty))
    {
        return Exception(fc, MB_EX_ILLEGAL_DATA_ADDRESS, rsp);
    }
    for (i = 0U; i < qty; i++)
    {
        regs[i] = Get16(&req[6U + 2U * i]);
    }
    ex = m->write_holding_registers(m->ctx, addr, qty, regs);
    if (ex != MB_EX_NONE)
    {
        return Exception(fc, ex, rsp);
    }
    (void)memcpy(rsp, req, 5U);
    return 5U;
}

/* 0x16: result = (current AND and_mask) OR (or_mask AND NOT and_mask), specification 6.16 */
static uint16_t MaskWriteReg(const Mb_Map *m, const uint8_t *req, uint16_t len, uint8_t *rsp)
{
    const uint8_t fc = MB_FC_MASK_WRITE_REGISTER;
    uint16_t addr;
    uint16_t and_mask;
    uint16_t or_mask;
    uint16_t cur = 0U;
    uint8_t ex;

    if ((m->mask_write_holding_register == NULL) &&
        ((m->read_holding_registers == NULL) || (m->write_holding_registers == NULL)))
    {
        return Exception(fc, MB_EX_ILLEGAL_FUNCTION, rsp);
    }
    if (len != 7U)
    {
        return Exception(fc, MB_EX_ILLEGAL_DATA_VALUE, rsp);
    }
    addr = Get16(&req[1]);
    and_mask = Get16(&req[3]);
    or_mask = Get16(&req[5]);
    if (m->mask_write_holding_register != NULL)
    {
        /* RATIONALE (MBTCP-031): read and write as two callbacks leave a window in which an interrupt or another task
         * can change the register; its change is then lost. The application's callback can close that window. */
        ex = m->mask_write_holding_register(m->ctx, addr, and_mask, or_mask);
    }
    else
    {
        ex = m->read_holding_registers(m->ctx, addr, 1U, &cur);
        if (ex == MB_EX_NONE)
        {
            cur = (uint16_t)((cur & and_mask) | (or_mask & (uint16_t)~and_mask));
            ex = m->write_holding_registers(m->ctx, addr, 1U, &cur);
        }
    }
    if (ex != MB_EX_NONE)
    {
        return Exception(fc, ex, rsp);
    }
    (void)memcpy(rsp, req, 7U);
    return 7U;
}

/* 0x17 through read_write_holding_registers (MBTCP-041), request already checked by ReadWriteRegs.
 * RATIONALE: write and read as two callbacks leave a window in which an interrupt or another task can change the
 * registers; the read part then does not show the state right after the write. The one-call form needs the write
 * values and the read result at the same time: two arrays (about 250 bytes more stack than the two-call path, which
 * keeps one), so it lives in its own function and the two-call path keeps its frame. */
static MB_NOINLINE uint16_t ReadWriteRegsOne(const Mb_Map *m, const uint8_t *req, uint16_t waddr, uint16_t wqty,
                                             uint16_t raddr, uint16_t rqty, uint8_t *rsp)
{
    const uint8_t fc = MB_FC_READ_WRITE_MULTIPLE_REGISTERS;
    uint16_t win[MB_MAX_RW_WRITE_REGS];
    uint16_t out[MB_MAX_READ_REGS];
    uint16_t i;
    uint8_t ex;

    for (i = 0U; i < wqty; i++)
    {
        win[i] = Get16(&req[10U + 2U * i]);
    }
    (void)memset(out, 0, (size_t)rqty * 2U); /* MBTCP-045 */
    ex = m->read_write_holding_registers(m->ctx, waddr, wqty, win, raddr, rqty, out);
    if (ex != MB_EX_NONE)
    {
        return Exception(fc, ex, rsp);
    }
    rsp[0] = fc;
    rsp[1] = (uint8_t)(rqty * 2U);
    for (i = 0U; i < rqty; i++)
    {
        Put16(&rsp[2U + 2U * i], out[i]);
    }
    return (uint16_t)(2U + 2U * rqty);
}

/* 0x17: the write is performed before the read (specification 6.17) */
static uint16_t ReadWriteRegs(const Mb_Map *m, const uint8_t *req, uint16_t len, uint8_t *rsp)
{
    const uint8_t fc = MB_FC_READ_WRITE_MULTIPLE_REGISTERS;
    uint16_t regs[MB_MAX_READ_REGS];
    uint16_t raddr;
    uint16_t rqty;
    uint16_t waddr;
    uint16_t wqty;
    uint16_t i;
    uint8_t ex;

    if ((m->read_write_holding_registers == NULL) &&
        ((m->read_holding_registers == NULL) || (m->write_holding_registers == NULL)))
    {
        return Exception(fc, MB_EX_ILLEGAL_FUNCTION, rsp);
    }
    if (len < 10U)
    {
        return Exception(fc, MB_EX_ILLEGAL_DATA_VALUE, rsp);
    }
    raddr = Get16(&req[1]);
    rqty = Get16(&req[3]);
    waddr = Get16(&req[5]);
    wqty = Get16(&req[7]);
    if ((rqty == 0U) || (rqty > MB_MAX_READ_REGS) || (wqty == 0U) || (wqty > MB_MAX_RW_WRITE_REGS) ||
        (req[9] != (uint8_t)(wqty * 2U)) || (len != (uint16_t)(10U + wqty * 2U)))
    {
        return Exception(fc, MB_EX_ILLEGAL_DATA_VALUE, rsp);
    }
    if (!RangeOk(raddr, rqty) || !RangeOk(waddr, wqty))
    {
        return Exception(fc, MB_EX_ILLEGAL_DATA_ADDRESS, rsp);
    }
    if (m->read_write_holding_registers != NULL)
    {
        return ReadWriteRegsOne(m, req, waddr, wqty, raddr, rqty, rsp);
    }
    for (i = 0U; i < wqty; i++)
    {
        regs[i] = Get16(&req[10U + 2U * i]);
    }
    ex = m->write_holding_registers(m->ctx, waddr, wqty, regs);
    if (ex == MB_EX_NONE)
    {
        (void)memset(regs, 0, (size_t)rqty * 2U); /* MBTCP-045 */
        ex = m->read_holding_registers(m->ctx, raddr, rqty, regs);
    }
    if (ex != MB_EX_NONE)
    {
        return Exception(fc, ex, rsp);
    }
    rsp[0] = fc;
    rsp[1] = (uint8_t)(rqty * 2U);
    for (i = 0U; i < rqty; i++)
    {
        Put16(&rsp[2U + 2U * i], regs[i]);
    }
    return (uint16_t)(2U + 2U * rqty);
}

#define DEVID_LAST_BASIC 0x02U
#define DEVID_LAST_REGULAR 0x06U
#define DEVID_FIRST_EXTENDED 0x80U

/* object 'id': 1 present (*data, *len), 0 absent, -1 configuration error (basic object missing, object too long) */
static int DevIdObject(const Mb_Map *m, uint8_t id, const uint8_t **data, uint16_t *len)
{
    const Mb_Ident *d = m->ident;
    const char *s;
    size_t sl;

    if (id >= DEVID_FIRST_EXTENDED)
    {
        uint8_t n;

        if (d->extended == NULL)
        {
            return 0;
        }
        *data = NULL;
        n = d->extended(m->ctx, id, data);
        if (n == 0U)
        {
            return 0;
        }
        if ((*data == NULL) || (n > MB_DEVID_OBJECT_MAX))
        {
            return -1;
        }
        *len = n;
        return 1;
    }
    switch (id)
    {
    case 0U:
        s = d->vendor_name;
        break;
    case 1U:
        s = d->product_code;
        break;
    case 2U:
        s = d->revision;
        break;
    case 3U:
        s = d->vendor_url;
        break;
    case 4U:
        s = d->product_name;
        break;
    case 5U:
        s = d->model_name;
        break;
    case 6U:
        s = d->user_app_name;
        break;
    default:
        return 0; /* 0x07..0x7F: reserved, never provided */
    }
    /* RATIONALE (MBTCP-006): objects 0..2 are mandatory (specification 6.21); a missing one is a configuration error
     * like an over-long one, answered with 0x04 instead of an empty object the client takes as the value */
    if (s == NULL)
    {
        return (id <= DEVID_LAST_BASIC) ? -1 : 0;
    }
    sl = strlen(s);
    if (sl > MB_DEVID_OBJECT_MAX)
    {
        return -1;
    }
    *data = (const uint8_t *)s;
    *len = (uint16_t)sl;
    return 1;
}

/* conformity category of the map: 1 basic, 2 regular, 3 extended */
static uint8_t DevIdLevel(const Mb_Ident *d)
{
    if (d->extended != NULL)
    {
        return 3U;
    }
    if ((d->vendor_url != NULL) || (d->product_name != NULL) || (d->model_name != NULL) || (d->user_app_name != NULL))
    {
        return 2U;
    }
    return 1U;
}

/* 0x2B / 0x0E (specification 6.21), objects in mb_pdu.h (Mb_Ident). RATIONALE: a read code above the device's
 * conformity level is answered at that level, as the specification requires; an object id that is absent or beyond
 * the category in stream access restarts at object 0; a stream that does not fit sets "more follows" + next id. */
static uint16_t ReadDeviceId(const Mb_Map *m, const uint8_t *req, uint16_t len, uint8_t *rsp)
{
    const uint8_t fc = MB_FC_ENCAPSULATED_INTERFACE;
    uint8_t code;
    uint8_t obj;
    uint8_t level;
    uint16_t last;
    uint16_t id;
    uint16_t pos;
    uint16_t olen = 0U;
    const uint8_t *data = NULL;
    uint8_t n = 0U;
    int r;

    if ((m->ident == NULL) || (len < 2U) || (req[1] != MB_MEI_READ_DEVICE_ID))
    {
        return Exception(fc, MB_EX_ILLEGAL_FUNCTION, rsp);
    }
    if (len != 4U)
    {
        return Exception(fc, MB_EX_ILLEGAL_DATA_VALUE, rsp);
    }
    code = req[2];
    obj = req[3];
    if ((code < 1U) || (code > 4U))
    {
        return Exception(fc, MB_EX_ILLEGAL_DATA_VALUE, rsp);
    }
    level = DevIdLevel(m->ident);
    r = DevIdObject(m, obj, &data, &olen);
    if (code == 4U)
    {
        if (r == 0)
        {
            return Exception(fc, MB_EX_ILLEGAL_DATA_ADDRESS, rsp);
        }
        last = obj;
    }
    else
    {
        uint8_t cat = (code < level) ? code : level;

        last = (cat == 1U) ? DEVID_LAST_BASIC : ((cat == 2U) ? DEVID_LAST_REGULAR : 0xFFU);
        if ((obj > last) || (r == 0))
        {
            obj = 0U;
        }
    }
    rsp[0] = fc;
    rsp[1] = MB_MEI_READ_DEVICE_ID;
    rsp[2] = code;
    rsp[3] = (uint8_t)(0x80U | level); /* stream and individual access */
    rsp[4] = 0x00U; /* more follows */
    rsp[5] = 0x00U; /* next object id */
    pos = 7U;
    for (id = obj; id <= last; id++)
    {
        if ((id > DEVID_LAST_REGULAR) && (id < DEVID_FIRST_EXTENDED))
        {
            id = DEVID_FIRST_EXTENDED; /* 0x07..0x7F are reserved (last is 0xFF here) */
        }
        r = DevIdObject(m, (uint8_t)id, &data, &olen);
        if (r < 0)
        {
            return Exception(fc, MB_EX_SERVER_DEVICE_FAILURE, rsp);
        }
        if (r == 0)
        {
            continue;
        }
        if ((pos + 2U + olen) > MB_PDU_MAX)
        {
            rsp[4] = 0xFFU; /* stream continues with this object in the next request */
            rsp[5] = (uint8_t)id;
            break;
        }
        rsp[pos] = (uint8_t)id;
        rsp[pos + 1U] = (uint8_t)olen;
        (void)memcpy(&rsp[pos + 2U], data, olen);
        pos = (uint16_t)(pos + 2U + olen);
        n++;
    }
    rsp[6] = n;
    return pos;
}

/* 0x14 (specification 6.14). RATIONALE: every sub-request and the total response length are checked before the first
 * callback (a reply that would pass 253 bytes is 0x03, never truncated); sizes are summed in 32 bits. */
static uint16_t ReadFileRecord(const Mb_Map *m, const uint8_t *req, uint16_t len, uint8_t *rsp)
{
    const uint8_t fc = MB_FC_READ_FILE_RECORD;
    uint16_t regs[MB_MAX_FILE_READ_REGS];
    uint32_t total = 2U;
    uint16_t i;
    uint16_t k;
    uint16_t pos;
    uint8_t ex;

    if ((len < 2U) || (req[1] < 7U) || (req[1] > 0xF5U) || ((req[1] % 7U) != 0U) || (len != (uint16_t)(2U + req[1])))
    {
        return Exception(fc, MB_EX_ILLEGAL_DATA_VALUE, rsp);
    }
    for (i = 2U; i < len; i = (uint16_t)(i + 7U))
    {
        uint16_t cnt = Get16(&req[i + 5U]);

        total += 2U + 2U * (uint32_t)cnt;
        if ((cnt == 0U) || (total > MB_PDU_MAX))
        {
            return Exception(fc, MB_EX_ILLEGAL_DATA_VALUE, rsp);
        }
        if ((req[i] != MB_FILE_REF_TYPE) || (Get16(&req[i + 1U]) == 0U) ||
            (((uint32_t)Get16(&req[i + 3U]) + cnt) > (MB_FILE_RECORD_MAX + 1UL)))
        {
            return Exception(fc, MB_EX_ILLEGAL_DATA_ADDRESS, rsp);
        }
    }
    rsp[0] = fc;
    pos = 2U;
    for (i = 2U; i < len; i = (uint16_t)(i + 7U))
    {
        uint16_t cnt = Get16(&req[i + 5U]);

        (void)memset(regs, 0, sizeof(regs));
        ex = m->read_file_record(m->ctx, Get16(&req[i + 1U]), Get16(&req[i + 3U]), cnt, regs);
        if (ex != MB_EX_NONE)
        {
            return Exception(fc, ex, rsp);
        }
        rsp[pos] = (uint8_t)(1U + 2U * cnt);
        rsp[pos + 1U] = MB_FILE_REF_TYPE;
        for (k = 0U; k < cnt; k++)
        {
            Put16(&rsp[pos + 2U + 2U * k], regs[k]);
        }
        pos = (uint16_t)(pos + 2U + 2U * cnt);
    }
    rsp[1] = (uint8_t)(pos - 2U);
    return pos;
}

/* 0x15 (specification 6.15): the sub-requests are walked once to check every length, reference and range against the
 * request before anything is written; the response echoes the request. */
static uint16_t WriteFileRecord(const Mb_Map *m, const uint8_t *req, uint16_t len, uint8_t *rsp)
{
    const uint8_t fc = MB_FC_WRITE_FILE_RECORD;
    uint16_t regs[MB_MAX_FILE_WRITE_REGS];
    uint16_t i;
    uint16_t k;
    uint8_t ex;

    if ((len < 2U) || (req[1] < 9U) || (req[1] > 0xFBU) || (len != (uint16_t)(2U + req[1])))
    {
        return Exception(fc, MB_EX_ILLEGAL_DATA_VALUE, rsp);
    }
    for (i = 2U; i < len; i = (uint16_t)(i + 7U + 2U * Get16(&req[i + 5U])))
    {
        uint16_t cnt;

        if ((uint16_t)(len - i) < 7U)
        {
            return Exception(fc, MB_EX_ILLEGAL_DATA_VALUE, rsp);
        }
        cnt = Get16(&req[i + 5U]);
        if ((cnt == 0U) || (((uint32_t)len - i - 7U) < (2U * (uint32_t)cnt)))
        {
            return Exception(fc, MB_EX_ILLEGAL_DATA_VALUE, rsp);
        }
        if ((req[i] != MB_FILE_REF_TYPE) || (Get16(&req[i + 1U]) == 0U) ||
            (((uint32_t)Get16(&req[i + 3U]) + cnt) > (MB_FILE_RECORD_MAX + 1UL)))
        {
            return Exception(fc, MB_EX_ILLEGAL_DATA_ADDRESS, rsp);
        }
    }
    for (i = 2U; i < len; i = (uint16_t)(i + 7U + 2U * Get16(&req[i + 5U])))
    {
        uint16_t cnt = Get16(&req[i + 5U]);

        for (k = 0U; k < cnt; k++)
        {
            regs[k] = Get16(&req[i + 7U + 2U * k]);
        }
        ex = m->write_file_record(m->ctx, Get16(&req[i + 1U]), Get16(&req[i + 3U]), cnt, regs);
        if (ex != MB_EX_NONE)
        {
            return Exception(fc, ex, rsp);
        }
    }
    (void)memcpy(rsp, req, len);
    return len;
}

/* 0x18 (specification 6.18) */
static uint16_t ReadFifo(const Mb_Map *m, const uint8_t *req, uint16_t len, uint8_t *rsp)
{
    const uint8_t fc = MB_FC_READ_FIFO_QUEUE;
    uint16_t regs[MB_MAX_FIFO_COUNT];
    uint16_t cnt = 0U;
    uint16_t i;
    uint8_t ex;

    if (len != 3U)
    {
        return Exception(fc, MB_EX_ILLEGAL_DATA_VALUE, rsp);
    }
    (void)memset(regs, 0, sizeof(regs));
    ex = m->read_fifo(m->ctx, Get16(&req[1]), &cnt, regs);
    if (ex != MB_EX_NONE)
    {
        return Exception(fc, ex, rsp);
    }
    if (cnt > MB_MAX_FIFO_COUNT)
    {
        return Exception(fc, MB_EX_ILLEGAL_DATA_VALUE, rsp);
    }
    rsp[0] = fc;
    Put16(&rsp[1], (uint16_t)(2U + 2U * cnt));
    Put16(&rsp[3], cnt);
    for (i = 0U; i < cnt; i++)
    {
        Put16(&rsp[5U + 2U * i], regs[i]);
    }
    return (uint16_t)(5U + 2U * cnt);
}

int Mb_PduLengthOk(const uint8_t *req, uint16_t req_len)
{
    if ((req == NULL) || (req_len == 0U))
    {
        return 0;
    }
    switch (req[0])
    {
    case MB_FC_READ_COILS:
    case MB_FC_READ_DISCRETE_INPUTS:
    case MB_FC_READ_HOLDING_REGISTERS:
    case MB_FC_READ_INPUT_REGISTERS:
    case MB_FC_WRITE_SINGLE_COIL:
    case MB_FC_WRITE_SINGLE_REGISTER:
        return req_len == 5U;
    case MB_FC_MASK_WRITE_REGISTER:
        return req_len == 7U;
    case MB_FC_WRITE_MULTIPLE_COILS:
    case MB_FC_WRITE_MULTIPLE_REGISTERS:
        return (req_len >= 6U) && (req_len == (uint16_t)(6U + req[5]));
    case MB_FC_READ_WRITE_MULTIPLE_REGISTERS:
        return (req_len >= 10U) && (req_len == (uint16_t)(10U + req[9]));
    case MB_FC_ENCAPSULATED_INTERFACE:
        return (req_len < 2U) || (req[1] != MB_MEI_READ_DEVICE_ID) || (req_len == 4U);
    case MB_FC_READ_FILE_RECORD:
    case MB_FC_WRITE_FILE_RECORD:
        return (req_len >= 2U) && (req_len == (uint16_t)(2U + req[1]));
    case MB_FC_READ_FIFO_QUEUE:
        return req_len == 3U;
    default:
        return 1;
    }
}

uint16_t Mb_PduProcess(const Mb_Map *map, const uint8_t *req, uint16_t req_len, uint8_t *rsp)
{
    uint8_t fc;

    if ((map == NULL) || (req == NULL) || (rsp == NULL) || (req_len == 0U))
    {
        return 0U;
    }
    fc = req[0];
    if ((fc & 0x80U) != 0U)
    {
        /* RATIONALE (MBTCP-004): 0x80..0xFF are exception codes, not requests. Answering 0x81 with "0x81 0x01" would be
         * byte for byte the rejection of a 0x01 request; nothing is sent and the transport drops the connection. */
        return 0U;
    }
    switch (fc)
    {
    case MB_FC_READ_COILS:
        return ReadBits(fc, map->read_coils, map->ctx, req, req_len, rsp);
    case MB_FC_READ_DISCRETE_INPUTS:
        return ReadBits(fc, map->read_discrete_inputs, map->ctx, req, req_len, rsp);
    case MB_FC_READ_HOLDING_REGISTERS:
        return ReadRegs(fc, map->read_holding_registers, map->ctx, req, req_len, rsp);
    case MB_FC_READ_INPUT_REGISTERS:
        return ReadRegs(fc, map->read_input_registers, map->ctx, req, req_len, rsp);
    case MB_FC_WRITE_SINGLE_COIL:
        return WriteSingleCoil(map, req, req_len, rsp);
    case MB_FC_WRITE_SINGLE_REGISTER:
        return WriteSingleReg(map, req, req_len, rsp);
    case MB_FC_WRITE_MULTIPLE_COILS:
        return WriteMultipleCoils(map, req, req_len, rsp);
    case MB_FC_WRITE_MULTIPLE_REGISTERS:
        return WriteMultipleRegs(map, req, req_len, rsp);
    case MB_FC_MASK_WRITE_REGISTER:
        return MaskWriteReg(map, req, req_len, rsp);
    case MB_FC_READ_WRITE_MULTIPLE_REGISTERS:
        return ReadWriteRegs(map, req, req_len, rsp);
    case MB_FC_ENCAPSULATED_INTERFACE:
        if ((map->ident != NULL) && (req_len >= 2U) && (req[1] == MB_MEI_READ_DEVICE_ID))
        {
            return ReadDeviceId(map, req, req_len, rsp);
        }
        break; /* other MEI types: custom callback */
    case MB_FC_READ_FILE_RECORD:
        if (map->read_file_record != NULL)
        {
            return ReadFileRecord(map, req, req_len, rsp);
        }
        break; /* not provided: custom callback */
    case MB_FC_WRITE_FILE_RECORD:
        if (map->write_file_record != NULL)
        {
            return WriteFileRecord(map, req, req_len, rsp);
        }
        break;
    case MB_FC_READ_FIFO_QUEUE:
        if (map->read_fifo != NULL)
        {
            return ReadFifo(map, req, req_len, rsp);
        }
        break;
    default:
        break;
    }
    if (map->custom != NULL)
    {
        uint16_t n = map->custom(map->ctx, req, req_len, rsp);

        if (n > MB_PDU_MAX)
        {
            return Exception(fc, MB_EX_SERVER_DEVICE_FAILURE, rsp);
        }
        if (n != 0U)
        {
            return n;
        }
    }
    return Exception(fc, MB_EX_ILLEGAL_FUNCTION, rsp);
}

int Mb_IdentValid(const Mb_Ident *id)
{
    const char *o[7];
    uint32_t i;

    if (id == NULL)
    {
        return 1;
    }
    if ((id->vendor_name == NULL) || (id->product_code == NULL) || (id->revision == NULL))
    {
        return 0;
    }
    o[0] = id->vendor_name;
    o[1] = id->product_code;
    o[2] = id->revision;
    o[3] = id->vendor_url;
    o[4] = id->product_name;
    o[5] = id->model_name;
    o[6] = id->user_app_name;
    for (i = 0U; i < 7U; i++)
    {
        if ((o[i] != NULL) && (strlen(o[i]) > (size_t)MB_DEVID_OBJECT_MAX))
        {
            return 0;
        }
    }
    return 1;
}

uint32_t Mb_GetVersion(void)
{
    return (uint32_t)MB_VERSION; /* the version this file was built with: the binary's */
}

int Mb_CheckCompat(uint32_t header_version, uint32_t map_size, uint32_t ident_size)
{
    /* RATIONALE (MBTCP-044): the same version number with another struct size means mixed headers (a copied older
     * mb_pdu.h in the application); the library would read callbacks past the end of the caller's Mb_Map. */
    if ((header_version != (uint32_t)MB_VERSION) || (map_size != (uint32_t)sizeof(Mb_Map)) ||
        (ident_size != (uint32_t)sizeof(Mb_Ident)))
    {
        return MB_ERR_COMPAT;
    }
    return MB_COMPAT_OK;
}
