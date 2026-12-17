# eSPL Modbus - TCP server and RTU slave

Independent of the MCU family: no driver or device header. No heap, no OS. Version: `MB_VERSION_*` in `mb_pdu.h`.

| File | Content |
|---|---|
| `mb_pdu.c/.h` | Modbus application layer: 0x01 to 0x06, 0x0F, 0x10, 0x16, 0x17, device identification 0x2B / 0x0E, optional 0x14, 0x15, 0x18, hook for custom function codes |
| `mbtcp_server.c/.h` | Modbus TCP server on the lwIP raw API |
| `mbrtu_slave.c/.h` | Modbus RTU slave (RS-232 / RS-485). Needs neither lwIP nor eSPL LAN, only a UART port written by the application |

Quick start with complete code: [USAGE.md](USAGE.md). The full contract of each function is in the header comments.

For RTU master or TCP client use `../Modbus-SM`. Do not link both copies into one firmware, the symbol names are the same.

## Duties of the application

- Map callbacks run from the main loop, never from an interrupt, and must not block. Data shared with interrupts needs
  the application's own protection.
- **A slow operation** must not run inside a callback: start it there, return, and let the master read a status register.
- **RTU time base:** a free-running 32-bit microsecond counter that wraps at 2^32 (a 1 MHz timer). `DWT->CYCCNT` divided
  by the clock does not meet this.
- **RTU retries:** a master time-out does not mean "not executed". One-shot commands need a sequence number or a result
  register that the master reads back before it retries.
- Modbus has no authentication. Use it only in a trusted network or restrict clients with `accept_filter`.

Not included: ASCII serial line.

## Status

Host-tested, including fuzz and mutation tests. The TCP server and the RTU slave were also run on an STM32F407 board.

MIT license (repository `LICENSE`).
