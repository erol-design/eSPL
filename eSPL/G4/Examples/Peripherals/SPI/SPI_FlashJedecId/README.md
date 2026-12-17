# SPI_FlashJedecId

## Description

Reads an external SPI NOR flash (W25Qxx, MX25Lxx, GD25Qxx, ...) on SPI1 with a software chip
select on a GPIO: release from deep power-down (0xAB), JEDEC ID (0x9F) with the capacity decoded
from its 2^n code, status register 1 (0x05) and the first 16 bytes (0x03). Read-only. Shows the
/CS duty of `SPI_NSS_SOFT` (GPIO high before `SPI_Enable`, low only around one command), one
read per written frame also for dummy bytes, and an all-0x00 / all-0xFF answer reported as
"no flash".

## Hardware

NUCLEO-G431RB and a 3.3 V SPI NOR flash module:

| MCU pin | Arduino | Function | Flash |
|---|---|---|---|
| PB3 | D3 | SPI1_SCK (AF5) | CLK |
| PA7 | D11 | SPI1_MOSI (AF5) | DI (IO0) |
| PA6 | D12 | SPI1_MISO (AF5) | DO (IO1) |
| PB6 | D10 | GPIO output | /CS |

Plus 3V3 and GND; /WP and /HOLD high. SCK is on D3 because D13 (PA5) is the LED (PB3 is also
the SWO trace pin, connected to the ST-LINK T_SWO through SB15: SWO tracing is not available
while this example runs). Arduino labels checked against UM2505 Rev 7 Table 15, AF5 against
DS12589. Console:
ST-LINK virtual COM port, 115200 8N1.

## Expected result

With a W25Q64 (example):

```
SPI_FlashJedecId: SPI NOR flash on SPI1 (PB3 SCK, PA7 MOSI, PA6 MISO, PB6 CS)
JEDEC ID: manufacturer 0x000000EF, type 0x00000040, capacity code 0x00000017
capacity 2^code bytes = 8192 KiB
status register 1: 0x00000000 (idle)
first 16 bytes: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
```

Without a flash: `JEDEC ID: manufacturer 0x000000FF, ...` and
`no flash answered (check wiring, /CS and 3.3 V supply)`.

## Driver calls

`RCC_GpioClockEnable`, `GPIO_Init`, `GPIO_Write`, `RCC_EnablePeriphClock`, `SPI_Init`,
`SPI_Enable`, `SPI_TryWrite8`, `SPI_TryRead8`.
