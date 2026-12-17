# QSPI_FlashJedecId

## Description

Reads a serial NOR flash (W25Qxx, MX25Lxx, IS25LPxx) on QUADSPI bank 1 in single-line mode at
8 MHz. It never writes or erases anything. Commands:

- release from deep power-down (0xAB)
- JEDEC ID (0x9F, 3 bytes)
- status register 1 (0x05)
- Fast Read (0x0B, 24-bit address, 8 dummy clocks) of 16 bytes at address 0

The same 16 bytes are then read through the memory-mapped window at 0x9000 0000 and compared.
The example leaves memory-mapped mode the documented way and reads the status once more in
indirect mode.

What the example shows:

- `QSPI_Init` with interrupts masked (ES0430 2.6.3 workaround window).
- The SR flags cleared after `QSPI_Enable`.
- `QSPI_GetStartTrigger` deciding whether `QSPI_CommConfig` (CCR write) or `QSPI_SetAddress`
  (AR write) starts a command.
- An instruction-only command as indirect write without data phase (ES0430 2.6.1).
- TCF cleared before the next trigger.
- The exit from memory-mapped mode:
  1. `QSPI_Abort`
  2. bounded `QSPI_AbortPoll`
  3. clear TCF
  4. `QSPI_Disable`
  5. `QSPI_Init` (ES0430 2.6.3)

On a SKU without QUADSPI (G431, G441, G411, G414) the example only prints
`QSPI_FlashJedecId: needs a SKU with QUADSPI (NUCLEO-G474RE)`.

## Hardware

NUCLEO-G474RE and a 3.3 V SPI NOR flash module on the morpho connectors (QUADSPI1, all AF10):

| MCU pin | QUADSPI | Flash pin |
|---|---|---|
| PB10 | CLK | CLK |
| PB11 | BK1_NCS | /CS |
| PB1 | BK1_IO0 | DI (IO0) |
| PB0 | BK1_IO1 | DO (IO1) |
| PA7 | BK1_IO2 | /WP (IO2) |
| PA6 | BK1_IO3 | /HOLD or /RESET (IO3) |

The internal pull-up keeps /CS inactive while the pin is not driven. In single-line mode the
QUADSPI itself drives IO2 low (/WP active, which only blocks status-register writes: harmless
for this read-only test) and IO3 high (/HOLD inactive) during every command (RM0440 20.3.4);
the pull-ups on IO2 / IO3 only define the lines between commands. Connector positions (UM2505
Rev 7 Table 16): PB10 = CN10 pin 25 (also D6), PB11 = CN10 pin 18, PB1 = CN10 pin 24,
PB0 = CN7 pin 34 (also A3), PA7 = CN10 pin 15 (also D11), PA6 = CN10 pin 13 (also D12).

Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

Output with a W25Q128JV (16 MB), as an example:

```
QSPI_FlashJedecId: serial NOR on QUADSPI bank 1 (PB10 CLK, PB11 NCS, PB1/PB0/PA7/PA6 IO0..3), read only
JEDEC ID: manufacturer 0x000000EF, type 0x00000040, capacity 0x00000018 (2^n bytes)
status register 1: 0x00000000
indirect 0x0B @0:  FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
mapped   0x9000 0000: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
status after memory-mapped exit: 0x00000000
QSPI flash read OK
```

Without a flash, the ID reads all 0x00 or all 0xFF and the result is `QSPI flash read FAILED`.
The LED blinks slowly when the read is OK and fast when it failed.

## Driver calls

`RCC_SetKernelClock`, `RCC_EnablePeriphClock`, `RCC_GpioClockEnable`, `GPIO_Init`, `QSPI_Init`,
`QSPI_Enable`, `QSPI_ClearFlags`, `QSPI_GetStartTrigger`, `QSPI_CommConfig`, `QSPI_SetAddress`,
`QSPI_TryRead8`, `QSPI_GetStatus`, `QSPI_Abort`, `QSPI_AbortPoll`, `QSPI_Disable`.
