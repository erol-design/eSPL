# Autometry Modbus-SM - quick start

This page shows how to put a Modbus slave into a product in four steps. The details are in [README.md](README.md) and in the comments of the three headers.

| You want | Files to add to the project | Needs |
|---|---|---|
| Modbus TCP server (Ethernet) | `mb_pdu.c`, `mbtcp_server.c` | lwIP 2.2.1-espl with `LWIP_TCP = 1` (eSPL/LAN) |
| Modbus RTU slave (RS-485 / RS-232) | `mb_pdu.c`, `mbrtu_slave.c` | a UART and a free-running 1 MHz 32-bit timer |
| Both | all three | both of the above |
| Modbus RTU master | `mb_pdu.c`, `mb_master.c`, `mbrtu_slave.c` (CRC), `mbrtu_master.c` | the same UART port contract as the RTU slave |
| Modbus TCP client | `mb_pdu.c`, `mb_master.c`, `mbtcp_server.c` (constants only, may be linked or not), `mbtcp_client.c` | lwIP as for the server; a 1 MHz 32-bit counter |

The two transports share one data map: write your data callbacks once and hand the same map to both.

Supported function codes: 0x01 0x02 0x03 0x04 0x05 0x06 0x0F 0x10 0x16 0x17, 0x2B/0x0E (device identification),
optional 0x14 0x15 0x18 and a hook for custom codes. Master side: [README.md](README.md) (examples for the RTU
master and the TCP client). Not included: ASCII serial line.

## Step 1 - the data map (common to TCP and RTU)

The library does not own your data. For each data table you support you write one small function; the library calls
it with an address and a count. Leave a callback `NULL` and the function codes that need it are answered with
exception 0x01 (illegal function).

```c
#include <string.h>
#include "mb_pdu.h"

#define N_COILS 16U
#define N_HOLD 100U
#define N_INPUT 10U

static uint8_t g_coils[(N_COILS + 7U) / 8U]; /* bit i of the coil table = byte i / 8, bit i % 8 */
static uint16_t g_hold[N_HOLD];             /* holding registers: read / write */
static uint16_t g_input[N_INPUT];           /* input registers: read only (measurements, status) */

/* ---- coils (0x01 read, 0x05 / 0x0F write) ---- */
static uint8_t rd_coils(void *ctx, uint16_t addr, uint16_t count, uint8_t *out)
{
    uint16_t i;
    (void)ctx;
    if ((uint32_t)addr + count > N_COILS)
    {
        return MB_EX_ILLEGAL_DATA_ADDRESS;
    }
    for (i = 0U; i < count; i++) /* out is zeroed by the library: only set the 1 bits */
    {
        uint16_t c = (uint16_t)(addr + i);
        if (((g_coils[c / 8U] >> (c % 8U)) & 1U) != 0U)
        {
            out[i / 8U] = (uint8_t)(out[i / 8U] | (1U << (i % 8U)));
        }
    }
    return MB_EX_NONE;
}

static uint8_t wr_coils(void *ctx, uint16_t addr, uint16_t count, const uint8_t *in)
{
    uint16_t i;
    (void)ctx;
    if ((uint32_t)addr + count > N_COILS)
    {
        return MB_EX_ILLEGAL_DATA_ADDRESS;
    }
    for (i = 0U; i < count; i++)
    {
        uint16_t c = (uint16_t)(addr + i);
        uint8_t m = (uint8_t)(1U << (c % 8U));
        if (((in[i / 8U] >> (i % 8U)) & 1U) != 0U)
        {
            g_coils[c / 8U] = (uint8_t)(g_coils[c / 8U] | m);
        }
        else
        {
            g_coils[c / 8U] = (uint8_t)(g_coils[c / 8U] & (uint8_t)~m);
        }
    }
    return MB_EX_NONE;
}

/* ---- holding registers (0x03 read, 0x06 / 0x10 / 0x16 / 0x17 write) ---- */
static uint8_t rd_hold(void *ctx, uint16_t addr, uint16_t count, uint16_t *out)
{
    (void)ctx;
    if ((uint32_t)addr + count > N_HOLD)
    {
        return MB_EX_ILLEGAL_DATA_ADDRESS;
    }
    (void)memcpy(out, &g_hold[addr], (size_t)count * 2U); /* host order: the library does the byte swap */
    return MB_EX_NONE;
}

static uint8_t wr_hold(void *ctx, uint16_t addr, uint16_t count, const uint16_t *in)
{
    (void)ctx;
    if ((uint32_t)addr + count > N_HOLD)
    {
        return MB_EX_ILLEGAL_DATA_ADDRESS;
    }
    (void)memcpy(&g_hold[addr], in, (size_t)count * 2U);
    return MB_EX_NONE;
}

/* ---- input registers (0x04 read) ---- */
static uint8_t rd_input(void *ctx, uint16_t addr, uint16_t count, uint16_t *out)
{
    (void)ctx;
    if ((uint32_t)addr + count > N_INPUT)
    {
        return MB_EX_ILLEGAL_DATA_ADDRESS;
    }
    (void)memcpy(out, &g_input[addr], (size_t)count * 2U);
    return MB_EX_NONE;
}

/* ---- device identification (0x2B / 0x0E): the three basic objects are mandatory ---- */
static const Mb_Ident g_ident = {
    .vendor_name = "Autometry",
    .product_code = "EXAMPLE-01",
    .revision = "1.0",
};

/* designated initialisers: every member not named here is NULL ("not supported") */
static const Mb_Map g_map = {
    .read_coils = rd_coils,
    .write_coils = wr_coils,
    .read_holding_registers = rd_hold,
    .write_holding_registers = wr_hold,
    .read_input_registers = rd_input,
    .ident = &g_ident,
};
```

Rules for the callbacks:

- **Addresses are 0-based.** A master tool that shows "40001" means holding register address 0; "30005" is input
  register 4. The library never sees the 4xxxx / 3xxxx numbers.
- **Check `addr + count` against your table size** (in 32 bits, as above) and return
  `MB_EX_ILLEGAL_DATA_ADDRESS` when it does not fit. Quantity limits (125 registers, 2000 coils ...) are already
  checked by the library before your callback is called.
- **Return a value:** `MB_EX_NONE` on success; `MB_EX_ILLEGAL_DATA_VALUE` (0x03) for a value you do not accept (a set
  point out of range); `MB_EX_SERVER_DEVICE_BUSY` (0x06) while a long operation runs. Any value that is not a Modbus
  exception code goes out as 0x04 (server device failure).
- **Do not block.** The callbacks run in your main loop (RTU) or lwIP service loop (TCP), never in an interrupt. A flash
  write or a calibration is started by the callback and finished by the application; the master polls a status
  register (`../modbus/README.md`, "Duties of the application").
- **Data shared with an interrupt or another task needs your own protection** (mask the interrupt / take the mutex
  inside the callback). 0x16 mask write is a read callback plus a write callback by default; if the register is also
  changed by an interrupt, give the map a `mask_write_holding_register` callback that does it in one locked step.
  0x17 (write, then read) is the same: `read_write_holding_registers` does both in one call (about 260 B more stack).

## Start-up check (version and build compatibility)

Call the compatibility checks once at start-up, before a transport is started. They compare the headers your code was
built with against the library binary (version and struct sizes) and fail, for example, when an old copy of
`mb_pdu.h` sits in the project: `MB_CHECK_COMPAT() == MB_COMPAT_OK`, and for each transport in use
`MBTCP_CHECK_COMPAT() == MBTCP_OK` / `MBRTU_CHECK_COMPAT() == MBRTU_OK`. On a failure do not start Modbus and report
it; the library does not repair it. `MB_VERSION_STRING` ("1.0.0") and `Mb_GetVersion()` give the version for logs or a
device identification object.

## Step 2a - Modbus TCP server

Prerequisites: lwIP is initialised with `LWIP_TCP = 1` (eSPL/LAN: `LAN_LWIP_TCP=1`), the netif is added and
`lan_rand_init()` returned 0 (TCP sequence numbers must not be predictable). `../Examples/H753_QuickStart` shows
the board bring-up.

```c
#include "mbtcp_server.h"

static MbTcp_Server g_mbs; /* static storage: lwIP keeps pointers into it */

int app_modbus_tcp_start(void)
{
    MbTcp_Config cfg = {
        .port = 502,                    /* 0 also means 502 */
        .unit_id = MBTCP_UNIT_ANY,      /* or your unit id 0..255 */
        .idle_timeout_s = 60,           /* close a client silent for 60 s; 0: never */
        .keepalive_s = 10,              /* detect a pulled cable; needs LWIP_TCP_KEEPALIVE = 1 */
        .max_conn = 2,                  /* 0: MBTCP_MAX_CONN (default 4) */
        .map = &g_map,
    };
    (void)MbTcp_ServerInit(&g_mbs);    /* puts the object into a known state (needed if it is not static) */
    return (MbTcp_Start(&g_mbs, &cfg) == MBTCP_OK) ? 0 : -1;
}
```

Call it once after the network is up. Nothing else is needed: requests are served from the lwIP service loop the
application already runs:

```c
for (;;)
{
    (void)lan_rx_service(&g_netif, 8U); /* received frames -> lwIP -> Modbus callbacks */
    sys_check_timeouts();               /* lwIP timers: TCP retransmission, Modbus idle timeout */
    /* ... the rest of the application ... */
}
```

`MbTcp_Start` return values: `MBTCP_ERR_PARAM` (NULL map, bad unit id, incomplete `ident`), `MBTCP_ERR_MEM` (no free
lwIP TCP pcb: raise `MEMP_NUM_TCP_PCB` / `MEMP_NUM_TCP_PCB_LISTEN`), `MBTCP_ERR_BIND` (port in use; after a
`MbTcp_Stop` also for up to 2 minutes unless `SO_REUSE = 1`), `MBTCP_ERR_LAYOUT` (see "Compile-time options").

Useful extras:

- `MbTcp_GetStats(&g_mbs)`: counters (requests, exceptions, closed connections, framing errors ...).
- `cfg.clock_us`: a 1 MHz 32-bit counter (as in step 2b.1); then `cb_max_us` in the counters is the longest time your
  callbacks held the network loop. Watch it during development: a few hundred us is normal, milliseconds mean a
  callback blocks.
- `MbTcp_ConnCount(&g_mbs)`: clients connected now.
- `MbTcp_CurrentRequest(&g_mbs)` inside a callback: client IP, port, unit id (e.g. allow writes only from one
  address).
- `cfg.accept_filter`: refuse clients by IP address before they get a slot.
- `MbTcp_Stop(&g_mbs)`: drop all clients and close the port (not from inside a callback).

## Step 2b - Modbus RTU slave

The RTU slave does not touch the hardware. You write a small UART port (an interrupt handler and three callbacks) and
the library does the framing, CRC, addressing and timing. The example is STM32F4 with the standard peripheral library:
USART2 on RS-485, driver enable on PD7, TIM5 as the microsecond counter. Other MCUs need the same five pieces.

### 2b.1 Time base: a 1 MHz 32-bit counter

```c
#include "stm32f4xx.h"
#include "mbrtu_slave.h"

static void timebase_init(void) /* TIM5 is 32 bit on STM32F4; TIM2 is the other one */
{
    RCC_ClocksTypeDef clk;
    TIM_TimeBaseInitTypeDef tb;
    uint32_t tclk;

    RCC_APB1PeriphClockCmd(RCC_APB1Periph_TIM5, ENABLE);
    RCC_GetClocksFreq(&clk);
    /* APB1 timers run at 2 x PCLK1 when the APB1 prescaler is not 1 (84 MHz at 168 MHz core) */
    tclk = (clk.HCLK_Frequency == clk.PCLK1_Frequency) ? clk.PCLK1_Frequency : 2U * clk.PCLK1_Frequency;
    TIM_TimeBaseStructInit(&tb);
    tb.TIM_Prescaler = (uint16_t)(tclk / 1000000U - 1U); /* 1 MHz */
    tb.TIM_Period = 0xFFFFFFFFU;                         /* wraps after 2^32 us, as the library expects */
    TIM_TimeBaseInit(TIM5, &tb);
    TIM_Cmd(TIM5, ENABLE);
}

static uint32_t now_us(void)
{
    return TIM5->CNT;
}
```

Do not use `DWT->CYCCNT / MHz` directly: it jumps back to 0 every 25.6 s at 168 MHz and a frame is lost each time
(if no 32-bit timer is free, extend a shorter counter in software).

### 2b.2 Port callbacks and the UART interrupt

```c
#define DE_TX() (GPIOD->BSRR = (1UL << 7))         /* RS-485 driver on (transmit) */
#define DE_RX() (GPIOD->BSRR = (1UL << (7 + 16)))  /* driver off (receive) */

static MbRtu_Slave g_rtu;
static const uint8_t *volatile s_tx_buf;
static volatile uint16_t s_tx_len;
static volatile uint16_t s_tx_pos;

/* cfg.send: start sending a response; buf stays valid until MbRtu_TxDone */
static void rtu_send(void *ctx, const uint8_t *buf, uint16_t len)
{
    (void)ctx;
    s_tx_buf = buf;
    s_tx_len = len;
    s_tx_pos = 0U;
    DE_TX();
    USART2->CR1 |= USART_CR1_TXEIE; /* the TXE interrupt writes the bytes */
}

/* cfg.lock: mask / unmask the UART interrupt around the library's short critical section */
static void rtu_lock(void *ctx, int lock)
{
    (void)ctx;
    if (lock != 0)
    {
        NVIC_DisableIRQ(USART2_IRQn);
    }
    else
    {
        NVIC_EnableIRQ(USART2_IRQn);
    }
}

/* cfg.tx_abort: the end of a response never came (lost interrupt): stop sending, release the bus */
static void rtu_tx_abort(void *ctx)
{
    (void)ctx;
    USART2->CR1 &= ~(USART_CR1_TXEIE | USART_CR1_TCIE);
    s_tx_len = 0U;
    DE_RX();
}

void USART2_IRQHandler(void)
{
    uint32_t sr = USART2->SR;
    uint32_t cr1 = USART2->CR1;

    if ((sr & (USART_SR_RXNE | USART_SR_ORE)) != 0U)
    {
        uint32_t t = now_us();               /* time stamp of every received character */
        uint8_t b = (uint8_t)USART2->DR;     /* SR then DR read: clears the error flags too */
        if ((sr & (USART_SR_ORE | USART_SR_NE | USART_SR_FE | USART_SR_PE)) != 0U)
        {
            MbRtu_RxError(&g_rtu, t);        /* parity / framing / noise / overrun: frame is discarded */
        }
        else
        {
            MbRtu_RxByte(&g_rtu, b, t);
        }
    }
    if (((sr & USART_SR_TXE) != 0U) && ((cr1 & USART_CR1_TXEIE) != 0U))
    {
        if (s_tx_pos < s_tx_len)
        {
            USART2->DR = s_tx_buf[s_tx_pos];
            s_tx_pos++;
        }
        if (s_tx_pos >= s_tx_len)            /* last byte in the shift register: wait for TC */
        {
            USART2->CR1 = (USART2->CR1 & ~USART_CR1_TXEIE) | USART_CR1_TCIE;
        }
    }
    if (((sr & USART_SR_TC) != 0U) && ((cr1 & USART_CR1_TCIE) != 0U))
    {
        USART2->CR1 &= ~USART_CR1_TCIE;
        DE_RX();                             /* only after TC (stop bit gone), not after TXE */
        MbRtu_TxDone(&g_rtu);
    }
}
```

### 2b.3 Start and main loop

```c
int app_modbus_rtu_start(void)
{
    MbRtu_Config cfg = {
        .address = 17,             /* own slave address 1..247 */
        .baud = 19200,             /* must match the UART setting; used for t1.5 / t3.5 */
        .map = &g_map,             /* the same map as the TCP server */
        .send = rtu_send,
        .lock = rtu_lock,
        .tx_abort = rtu_tx_abort,  /* required */
    };

    timebase_init();
    /* GPIO (PD5 TX, PD6 RX alternate function, PD7 output, DE_RX() first), USART2 19200 8E1, RXNE interrupt
     * enabled in the USART but the NVIC line still off */
    if (MbRtu_Init(&g_rtu, &cfg) != MBRTU_OK)
    {
        return -1; /* address not 1..247, baud 0, a NULL callback or an incomplete ident */
    }
    NVIC_EnableIRQ(USART2_IRQn); /* only after MbRtu_Init */
    return 0;
}

int main(void)
{
    /* clocks, ... */
    (void)app_modbus_rtu_start();
    for (;;)
    {
        (void)MbRtu_Poll(&g_rtu, now_us()); /* call it often: at least every 1.75 ms for the fastest response */
        /* ... the rest of the application (must not block for long) ... */
    }
}
```

`MbRtu_GetStats(&g_rtu)` gives the counters: frames, responses, CRC errors, line errors, dropped characters ...
With `clock_us` set, `cb_max_us` is the longest time your callbacks took for one request.
A climbing `crc_err` or `rx_err` points to wiring, termination or a baud / parity mismatch.

Optional `MbRtu_Config` fields:

- `relaxed_timing = 1`: accept gaps inside a frame (some USB-RS485 adapters and PC masters leave them; also for DMA
  ports without per-character time stamps). Only the t3.5 silence separates frames then; the CRC catches the rest.
- `reply_deadline_us`: drop a response that would come later than this after the request (set it below the master's
  timeout) so a late answer cannot collide with the master's retry.
- `clock_us`: the same microsecond counter as a function; makes `reply_deadline_us` include the time spent in your
  callbacks and fills `cb_max_us`.

## Step 3 - both at once

TCP and RTU can run together with the same `g_map`. Call `MbRtu_Poll` and the lwIP service in the same main loop;
both call the callbacks from that loop, so the callbacks are never re-entered.

## Step 4 - test from a PC

Any Modbus master tool works (a Modbus TCP client for port 502, an RTU master on a USB-RS485 adapter). A first check:

1. Read holding registers 0..9 (0x03): ten zeros.
2. Write 1234 into holding register 5 (0x06), read it back.
3. Read address 100 (one past `N_HOLD`): the answer must be exception 0x02.
4. Read device identification (0x2B / 0x0E, read code 1): "Autometry", "EXAMPLE-01", "1.0".

## Compile-time options

Set them in one configuration header or in the project's global defines, so every file sees the same values.

| Macro | Default | Meaning |
|---|---|---|
| `MBTCP_MAX_CONN` | 4 | TCP client slots in one `MbTcp_Server` (RAM: about 300 B + `MBTCP_RX_BUF` each) |
| `MBTCP_RX_BUF` | 520 | receive buffer per TCP connection (at least 260) |
| `MBTCP_TX_TIMEOUT_S` | 10 | a response lwIP cannot queue, or queued output without an ACK (client not reading), for this long resets the connection |
| `MBTCP_ADU_TIMEOUT_S` | 5 | a half-received request older than this closes the connection |
| `MBTCP_FC_STATS` | 0 | 1: per function code counters in `MbTcp_Stats` (+120 B) |
| `MBRTU_TX_MARGIN_US` | 20000 | RTU: extra time allowed for a response to leave before `tx_abort` |

If `mbtcp_server.c` and your file are built with different `MBTCP_MAX_CONN`, `MBTCP_RX_BUF` or `MBTCP_FC_STATS`,
`MbTcp_ServerInit` / `MbTcp_Start` return `MBTCP_ERR_LAYOUT` instead of corrupting memory: put the macros where
every file sees them.

## Common mistakes

| Symptom | Cause |
|---|---|
| Master reads the wrong register (off by one) | it uses 1-based "40001" numbers; library addresses are 0-based |
| Values look byte swapped | callback converted to big-endian itself; give host order, the library swaps |
| `MbTcp_Start` returns `MBTCP_ERR_BIND` right after a stop | old connections in TIME_WAIT; retry later or set `SO_REUSE = 1` |
| RTU answers only now and then | `MbRtu_Poll` called too rarely, or receive interrupt enabled before `MbRtu_Init` |
| RTU: last byte of every response corrupted | driver enable switched off at TXE instead of TC |
| RTU: no answer to a USB adapter, `t15_err` counts up | adapter leaves gaps inside frames: `relaxed_timing = 1` |
| RTU: a frame lost about every 25 s | time stamps from `DWT->CYCCNT / MHz`; use a 1 MHz 32-bit timer |
| Network stalls while a callback runs | the callback blocks (flash write, delay loop); start the work and return |
| Master retries a "start" command and it runs twice | a timeout does not mean "not executed"; make one-shot commands carry a sequence number (`../modbus/README.md`, "Duties of the application") |
