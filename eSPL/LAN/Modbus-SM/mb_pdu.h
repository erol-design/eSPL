/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Autometry (LICENSE at the repository root) */
/* Autometry Modbus-SM @version 1.1.0-dev (the single source is MB_VERSION_* below; mbtcp_server.h, mbrtu_slave.h,
 * mb_master.h, mbrtu_master.h and mbtcp_client.h are part of the same library and carry no version of their own).
 * CHANGELOG.md lists the releases. */
/* Modbus application layer (PDU), transport and family independent: no lwIP, SPL or device header.
 * Reference: MODBUS Application Protocol Specification V1.1b3 (modbus.org, 2012-04-26), sections 6 and 7.
 *
 * Usage: the application fills an Mb_Map with its data callbacks and hands it to the transport (mbtcp_server.c). The
 * transport calls Mb_PduProcess once per request PDU; the result is the response PDU (normal or exception).
 *
 * Function codes: 0x01 read coils, 0x02 read discrete inputs, 0x03 read holding registers, 0x04 read input registers,
 * 0x05 write single coil, 0x06 write single register, 0x0F write multiple coils, 0x10 write multiple registers,
 * 0x16 mask write register, 0x17 read/write multiple registers, 0x2B / 0x0E read device identification (basic objects,
 * stream and individual access). Any other code goes to the optional custom callback, otherwise exception 0x01.
 *
 * Check order (specification state diagrams): function code -> quantity / byte count / PDU length (0x03) ->
 * address range (0x02) -> application callback (its own code, normally 0x04).
 *
 * Data callbacks: addresses are the 0-based PDU addresses (the "40001" style numbers are a display convention and are not
 * used here). Bits are packed LSB first: bit 0 of byte 0 is the first addressed coil / input. Registers are in host order;
 * this layer does the big-endian conversion. A callback returns MB_EX_NONE on success, otherwise the exception code to
 * send: 0x01..0x06, 0x08, 0x0A or 0x0B (specification 7) go out as they are, any other value is an application error
 * and is sent as 0x04 SERVER DEVICE FAILURE (MBTCP-005). A NULL callback means "not supported": exception 0x01.
 *
 * Concurrency: the layer keeps no state (reentrant as far as the application's callbacks are). With lwIP NO_SYS every
 * call comes from the network service loop. Memory: no heap; stack up to about 600 bytes per call plus the callback
 * (arm-none-eabi-gcc 14.2 -Os / -O2, Cortex-M4: Mb_PduProcess 312 + ReadRegs 288; the register arrays of the handlers
 * are on the stack), about 860 for 0x17 through read_write_holding_registers (+ ReadWriteRegsOne 544 instead). */
#ifndef MB_PDU_H
#define MB_PDU_H

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- Version (METHOD 1.13, MBTCP-044) ----
 * The four numbers are the single source; no U suffix (MB_VERSION_STRING turns them into text). MB_VERSION_ENCODE has no
 * cast so that "#if MB_VERSION_AT_LEAST(1, 1, 0)" works in the preprocessor. Pre-release is only "-dev", carried in the
 * lowest byte: 0 = dev, 1 = release, so 1.0.0-dev < 1.0.0 < 1.0.1-dev. */
#define MB_VERSION_MAJOR 1
#define MB_VERSION_MINOR 1
#define MB_VERSION_PATCH 0
#define MB_VERSION_DEV 1 /* 1 = "-dev" pre-release, 0 = release */

#if (MB_VERSION_MAJOR < 0) || (MB_VERSION_MAJOR > 255) || (MB_VERSION_MINOR < 0) || (MB_VERSION_MINOR > 255) ||         \
    (MB_VERSION_PATCH < 0) || (MB_VERSION_PATCH > 255)
#error "MB_VERSION_MAJOR/MINOR/PATCH must be 0..255 (8 bits per field in the encoding)"
#endif
#if (MB_VERSION_DEV != 0) && (MB_VERSION_DEV != 1)
#error "MB_VERSION_DEV must be 0 or 1"
#endif

/* 0xMMmmppRR, RR = 0 dev, 1 release */
#define MB_VERSION_ENCODE(ma, mi, pa, rel) (((ma) * 16777216UL) + ((mi) * 65536UL) + ((pa) * 256UL) + (rel))
/* the version this header gives the code built with it */
#define MB_VERSION MB_VERSION_ENCODE(MB_VERSION_MAJOR, MB_VERSION_MINOR, MB_VERSION_PATCH, (1 - MB_VERSION_DEV))
/* header is at least release ma.mi.pa (the same number with -dev is lower); works in #if */
#define MB_VERSION_AT_LEAST(ma, mi, pa) (MB_VERSION >= MB_VERSION_ENCODE((ma), (mi), (pa), 1UL))

#if MB_VERSION_DEV
#define MB_VERSION_SUFFIX "-dev"
#else
#define MB_VERSION_SUFFIX ""
#endif
#define MB_VERSION_STR_(x) #x
#define MB_VERSION_STR(x) MB_VERSION_STR_(x)
/* "1.0.0" or "1.0.0-dev" */
#define MB_VERSION_STRING                                                                                              \
    MB_VERSION_STR(MB_VERSION_MAJOR) "." MB_VERSION_STR(MB_VERSION_MINOR) "." MB_VERSION_STR(MB_VERSION_PATCH)          \
        MB_VERSION_SUFFIX

/* results of Mb_CheckCompat */
#define MB_COMPAT_OK 0
#define MB_ERR_COMPAT 1

#define MB_PDU_MAX 253U /* largest PDU: function code + 252 data bytes (specification 4.1) */

/* exception codes (specification 7) */
#define MB_EX_NONE 0x00U
#define MB_EX_ILLEGAL_FUNCTION 0x01U
#define MB_EX_ILLEGAL_DATA_ADDRESS 0x02U
#define MB_EX_ILLEGAL_DATA_VALUE 0x03U
#define MB_EX_SERVER_DEVICE_FAILURE 0x04U
#define MB_EX_ACKNOWLEDGE 0x05U
#define MB_EX_SERVER_DEVICE_BUSY 0x06U
#define MB_EX_MEMORY_PARITY_ERROR 0x08U /* 0x14 / 0x15: the record failed its consistency check (MBTCP-027) */
#define MB_EX_GATEWAY_PATH_UNAVAILABLE 0x0AU
#define MB_EX_GATEWAY_TARGET_FAILED 0x0BU

/* function codes */
#define MB_FC_READ_COILS 0x01U
#define MB_FC_READ_DISCRETE_INPUTS 0x02U
#define MB_FC_READ_HOLDING_REGISTERS 0x03U
#define MB_FC_READ_INPUT_REGISTERS 0x04U
#define MB_FC_WRITE_SINGLE_COIL 0x05U
#define MB_FC_WRITE_SINGLE_REGISTER 0x06U
#define MB_FC_WRITE_MULTIPLE_COILS 0x0FU
#define MB_FC_WRITE_MULTIPLE_REGISTERS 0x10U
#define MB_FC_MASK_WRITE_REGISTER 0x16U
#define MB_FC_READ_WRITE_MULTIPLE_REGISTERS 0x17U
#define MB_FC_READ_FILE_RECORD 0x14U
#define MB_FC_WRITE_FILE_RECORD 0x15U
#define MB_FC_READ_FIFO_QUEUE 0x18U
#define MB_FC_ENCAPSULATED_INTERFACE 0x2BU
#define MB_MEI_READ_DEVICE_ID 0x0EU

/* quantity limits (specification 6.x) */
#define MB_MAX_READ_BITS 2000U  /* 0x01, 0x02 */
#define MB_MAX_READ_REGS 125U   /* 0x03, 0x04, read part of 0x17 */
#define MB_MAX_WRITE_BITS 1968U /* 0x0F */
#define MB_MAX_WRITE_REGS 123U  /* 0x10 */
#define MB_MAX_RW_WRITE_REGS 121U /* write part of 0x17 */
#define MB_FILE_REF_TYPE 6U         /* 0x14 / 0x15 reference type (specification 6.14) */
#define MB_FILE_RECORD_MAX 0x270FU  /* last record number of a file */
#define MB_MAX_FILE_READ_REGS 124U  /* 0x14: one sub-request alone filling the response */
#define MB_MAX_FILE_WRITE_REGS 122U /* 0x15: one sub-request alone filling the request */
#define MB_MAX_FIFO_COUNT 31U       /* 0x18 */

/* longest single device identification object that fits a response (253 - 7 header - 2 object header) */
#define MB_DEVID_OBJECT_MAX 244U

    /* Device identification objects (specification 6.21, 0x2B / 0x0E).
     * Basic 0x00 VendorName, 0x01 ProductCode, 0x02 MajorMinorRevision (ASCII): all three mandatory; a NULL object,
     * like one longer than MB_DEVID_OBJECT_MAX bytes, is a configuration error and the request is answered with
     * exception 0x04 (never an empty or truncated object). Mb_IdentValid checks this; MbTcp_Start and MbRtu_Init
     * refuse such a map (MBTCP-006, MBTCP-027; extended objects come from a callback and stay checked per request).
     * Regular 0x03..0x06 (ASCII) and extended 0x80..0xFF (any bytes) are optional (MBTCP-017): NULL / no callback =
     * absent. Conformity level sent: 0x83 with an extended callback, else 0x82 with any regular object, else 0x81
     * (stream and individual access). Stream access (read codes 1..3) lists the present objects of the requested
     * category, answered at the device's level when the code is above it; individual access (code 4) to an absent
     * object is exception 0x02. Initialise the whole struct (static or "= {...}"): members left out must be NULL. */
    typedef struct
    {
        const char *vendor_name;
        const char *product_code;
        const char *revision;
        const char *vendor_url;    /* 0x03 */
        const char *product_name;  /* 0x04 */
        const char *model_name;    /* 0x05 */
        const char *user_app_name; /* 0x06 */
        /* 0x80..0xFF: sets *data, returns the length (1..MB_DEVID_OBJECT_MAX), 0 when the object does not exist; ctx is
         * the map's ctx. A length over the limit, or a NULL *data with a length, is a configuration error (0x04). */
        uint8_t (*extended)(void *ctx, uint8_t id, const uint8_t **data);
    } Mb_Ident;

    typedef struct
    {
        void *ctx; /* passed to every callback unchanged */

        /* 0x01 / 0x05 / 0x0F share the coil table, 0x02 the discrete inputs. out has (count + 7) / 8 bytes, zeroed by the
         * layer before the call (padding bits of the last byte must stay 0). */
        uint8_t (*read_coils)(void *ctx, uint16_t addr, uint16_t count, uint8_t *out);
        uint8_t (*read_discrete_inputs)(void *ctx, uint16_t addr, uint16_t count, uint8_t *out);
        /* in: (count + 7) / 8 bytes, unused bits of the last byte cleared by the layer */
        uint8_t (*write_coils)(void *ctx, uint16_t addr, uint16_t count, const uint8_t *in);

        /* 0x03 / 0x06 / 0x10 / 0x16 / 0x17 share the holding registers, 0x04 the input registers */
        uint8_t (*read_holding_registers)(void *ctx, uint16_t addr, uint16_t count, uint16_t *out);
        uint8_t (*read_input_registers)(void *ctx, uint16_t addr, uint16_t count, uint16_t *out);
        uint8_t (*write_holding_registers)(void *ctx, uint16_t addr, uint16_t count, const uint16_t *in);

        /* optional: any function code the layer does not handle. req / req_len: the whole request PDU (function code
         * first); rsp: MB_PDU_MAX bytes. Returns the response PDU length (1..MB_PDU_MAX), or 0 for "not supported"
         * (exception 0x01 is sent). A longer return value is a programming error: exception 0x04 is sent. */
        uint16_t (*custom)(void *ctx, const uint8_t *req, uint16_t req_len, uint8_t *rsp);

        const Mb_Ident *ident; /* NULL: 0x2B / 0x0E not supported */

        /* Optional (MBTCP-018), NULL: the function code goes to custom (else exception 0x01).
         * 0x14 / 0x15: 'count' registers of record 'record' (0..MB_FILE_RECORD_MAX) in file 'file' (1..0xFFFF); the
         * layer checks the reference type (6), record + count <= MB_FILE_RECORD_MAX + 1, the sizes and the total
         * length before the first call, then calls once per sub-request in request order. out is zeroed before the
         * call. A failing sub-request stops the request with its exception; earlier 0x15 sub-requests stay written. */
        uint8_t (*read_file_record)(void *ctx, uint16_t file, uint16_t record, uint16_t count, uint16_t *out);
        uint8_t (*write_file_record)(void *ctx, uint16_t file, uint16_t record, uint16_t count, const uint16_t *in);
        /* 0x18: queue at 'addr'; sets *count (0..MB_MAX_FIFO_COUNT, a larger value is answered with 0x03 as the
         * specification requires) and out[0 .. *count - 1], oldest first. *count is 0 and out zeroed on entry. */
        uint8_t (*read_fifo)(void *ctx, uint16_t addr, uint16_t *count, uint16_t *out);
        /* Optional (MBTCP-031): 0x16 mask write in one call; the application applies
         * reg = (reg AND and_mask) OR (or_mask AND NOT and_mask) under its own protection (interrupts masked, RTOS
         * mutex), so a writer in an interrupt or another task cannot slip in between. Then read_holding_registers /
         * write_holding_registers are not called for 0x16 and need not exist. NULL: the layer reads the register
         * through read_holding_registers and writes the result through write_holding_registers, two calls that are
         * NOT atomic: a change made between them is overwritten. The same holds for 0x17 (write, then read): see
         * read_write_holding_registers below. */
        uint8_t (*mask_write_holding_register)(void *ctx, uint16_t addr, uint16_t and_mask, uint16_t or_mask);
        /* Optional (MBTCP-041): 0x17 in one call; the application writes in[0 .. wcount - 1] at waddr, then reads
         * rcount registers at raddr into out (zeroed by the layer), both under its own protection, so the read part
         * shows the state right after the write. The layer checks quantities, byte count, length and both address
         * ranges before the call. Then read_holding_registers / write_holding_registers are not called for 0x17 and
         * need not exist. NULL: write callback, then read callback (two calls, not atomic, see
         * mask_write_holding_register). A returned exception is sent as it is; if the write already happened it stays
         * (the callback decides). Stack: this path holds the write values and the read result at once, about 260
         * bytes more than the two-call path. */
        uint8_t (*read_write_holding_registers)(void *ctx, uint16_t waddr, uint16_t wcount, const uint16_t *in,
                                                uint16_t raddr, uint16_t rcount, uint16_t *out);
    } Mb_Map;

    /* Processes one request PDU and writes the response PDU.
     * req / req_len: request PDU, function code first (the MBAP header or RTU address / CRC are not part of it).
     * rsp: at least MB_PDU_MAX bytes; may not overlap req.
     * Returns the response length in bytes (2 for an exception response), or 0 (nothing to send) when req_len is 0, map /
     * req / rsp is NULL, or the function code is 0x80..0xFF: those are exception codes, a response to them could not be
     * told apart from the rejection of a real request (0x81 0x01 = "0x01 illegal function"); mbtcp_server.c closes
     * the connection (MBTCP-004).
     * Writes (0x05, 0x06, 0x0F, 0x10, 0x16, 0x17) have happened when the callback returned MB_EX_NONE; for 0x16 and 0x17
     * a failing read callback after a successful write still yields the exception (the write is not undone).
     * Caller: map callbacks must not call Mb_PduProcess recursively with the same rsp buffer. They run to completion
     * before the response is built: a long operation (flash write, calibration) is started by the callback and run
     * by the application, with a command / status register pair and exception 0x06 while busy (README.md
     * "Long operations", MBTCP-020); there is no deferred response. */
    uint16_t Mb_PduProcess(const Mb_Map *map, const uint8_t *req, uint16_t req_len, uint8_t *rsp);

    /* Checks req_len against the length the request itself implies: 5 bytes for 0x01..0x06, 7 for 0x16, 4 for
     * 0x2B / 0x0E, 6 + byte count for 0x0F / 0x10, 10 + byte count for 0x17, 2 + byte count for 0x14 / 0x15, 3 for
     * 0x18. Returns 1 when they agree or the function
     * code has no length rule here (custom codes, other MEI types), 0 when they disagree or req_len is 0.
     * A disagreement means the transport's framing and the request do not match: Mb_PduProcess answers it with 0x03,
     * and a stream transport cannot tell where the next request starts (mbtcp_server.c closes the connection after
     * the response, MBTCP-009). Reads only req[0 .. req_len - 1]. */
    int Mb_PduLengthOk(const uint8_t *req, uint16_t req_len);

    /* 1 when id is NULL (no identification) or its objects 0x00..0x06 are usable: the three basic ones present, none
     * longer than MB_DEVID_OBJECT_MAX bytes; 0 otherwise (MBTCP-027). The extended callback is not called. */
    int Mb_IdentValid(const Mb_Ident *id);

    /* Version of the library BINARY (MB_VERSION_ENCODE format, pre-release included): the MB_VERSION mb_pdu.c was built
     * with (MBTCP-044). */
    uint32_t Mb_GetVersion(void);

    /* Compares the header the caller sees with the mb_pdu.c binary: version (pre-release included) and the size of
     * Mb_Map and Mb_Ident, which the application builds and the library reads (a map from a header with fewer callbacks
     * would be read past its end). Not called directly: MB_CHECK_COMPAT() passes the header side. Returns MB_COMPAT_OK,
     * or MB_ERR_COMPAT when any of them differs: do not use the library then, report it visibly, rebuild every unit with
     * the same headers (METHOD 1.13). It does not prove the compiler ABI (calling convention, enum size), it only catches
     * a version or size difference. */
    int Mb_CheckCompat(uint32_t header_version, uint32_t map_size, uint32_t ident_size);

/* once at start-up: MB_CHECK_COMPAT() != MB_COMPAT_OK means the library must not be used */
#define MB_CHECK_COMPAT() Mb_CheckCompat(MB_VERSION, (uint32_t)sizeof(Mb_Map), (uint32_t)sizeof(Mb_Ident))

#ifdef __cplusplus
}
#endif

#endif /* MB_PDU_H */
