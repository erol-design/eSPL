# eSPL Modbus-SM - slave and master

The library in `../modbus` (TCP server, RTU slave) with the master side added. Use either this copy or `../modbus` in one
firmware, not both: the symbol names are the same.

| File | Content |
|---|---|
| `mb_pdu`, `mbtcp_server`, `mbrtu_slave` | Server / slave side, see [../modbus/README.md](../modbus/README.md) and [USAGE.md](USAGE.md) |
| `mb_master.c/.h` | Request builder and response checker, common to both transports |
| `mbrtu_master.c/.h` | RTU master (RS-232 / RS-485), same UART port functions as the RTU slave |
| `mbtcp_client.c/.h` | Modbus TCP client on the lwIP raw API, one transaction at a time per client object |

There is no automatic retry and no automatic reconnect: every failure is reported (`MbM_Result`) and the application
decides.

## Results

`MBM_OK`, `MBM_EXCEPTION` (code in `exception`), `MBM_ERR_TIMEOUT`, `MBM_ERR_FRAME`, `MBM_ERR_RESPONSE`, `MBM_ERR_TX`,
`MBM_ERR_CONN`, `MBM_ERR_CONNECT`, `MBM_ERR_ABORTED`, and for a refused call `MBM_ERR_PARAM`, `MBM_ERR_BUSY`,
`MBM_ERR_STATE`, `MBM_ERR_COMPAT`, `MBM_ERR_LAYOUT`.

## RTU master, example

```c
#include "mbrtu_master.h"

static MbRtuM_Master g_mst;            /* static storage */
static uint16_t g_regs[10];

static void Done(void *ctx, const MbM_Request *req, MbM_Result res, uint8_t ex)
{
    (void)ctx; (void)req;
    if (res == MBM_OK) { /* g_regs valid */ }
    else if (res == MBM_EXCEPTION) { /* slave said no: ex */ }
    else { /* MbM_ResultName(res); after a timeout a write may have been executed */ }
}

void Rtu_MasterStart(void)
{
    MbRtuM_Config c = {0};
    c.baud = 19200U;
    c.response_timeout_us = 200000U;   /* slave's reply_deadline_us must be below this */
    c.send = Uart_Send;                /* same port functions as for the RTU slave */
    c.tx_abort = Uart_TxAbort;
    c.lock = Uart_Lock;
    c.done = Done;
    if ((MB_CHECK_COMPAT() != MB_COMPAT_OK) || (MBRTUM_CHECK_COMPAT() != MBM_OK) ||
        (MbRtuM_Init(&g_mst, &c) != MBM_OK)) { Fatal(); }
    /* UART receive interrupt: MbRtuM_RxByte(&g_mst, b, Tim_Us()); TC: MbRtuM_TxDone(&g_mst, Tim_Us()) */
}

void Rtu_MasterLoop(void)
{
    MbM_Request r;
    if (!MbRtuM_Busy(&g_mst)) {
        MbM_ReqReadHoldingRegisters(&r, 0U, 10U, g_regs);
        (void)MbRtuM_Submit(&g_mst, 17U, &r);
    }
    (void)MbRtuM_Poll(&g_mst, Tim_Us());
}
```

## TCP client, example

```c
#include "mbtcp_client.h"

static MbTcpC_Client g_cli;            /* static: zero-initialised, MbTcpC_Init optional */
static uint16_t g_in[4];
static uint32_t Clock_Us(void *ctx) { (void)ctx; return Tim_Us(); }  /* the 1 MHz 32-bit counter */

void Tcp_ClientLoop(void)              /* called with lan_rx_service / sys_check_timeouts */
{
    static const MbTcpC_Config cfg = {{192U, 168U, 1U, 20U}, 502U, 0U, 300000U, 10U, Clock_Us, NULL, Done, NULL};
    MbM_Request r;

    if (MbTcpC_State(&g_cli) == MBTCPC_CLOSED) {
        /* MbTcpC_ConnResult tells why; reconnect with the application's own back-off */
        (void)MbTcpC_Connect(&g_cli, &cfg);
    } else if (!MbTcpC_Busy(&g_cli)) {
        MbM_ReqReadInputRegisters(&r, 0U, 4U, g_in);
        (void)MbTcpC_Submit(&g_cli, 1U, &r);    /* allowed while still connecting */
    }
    (void)MbTcpC_Poll(&g_cli);
}
```

## Status

Development version. Host-tested. The TCP client and server were also run on NuMaker-M467HJ; the RTU master has not been
run on a board.

MIT license (repository `LICENSE`).
