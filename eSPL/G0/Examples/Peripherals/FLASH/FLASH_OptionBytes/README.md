# FLASH_OptionBytes

## Description

Reads `FLASH_OPTR` and prints every user option field decoded (RDP level, BOR, reset on
Stop / Standby / Shutdown entry, watchdog modes, bank configuration, SRAM parity, boot
selection, NRST mode), then the flash geometry, the wait states and the latched ECC event. Read
only: no option byte is programmed. Fields that a SKU does not have are left out at compile time.

## Hardware

NUCLEO-G0B1RE, no wiring. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

Factory option bytes of a NUCLEO-G0B1RE (FLASH_OPTR = 0xFFFFFEAA, RM0444 Table 17; values depend
on the board's history):

```
FLASH_OptionBytes: user option bytes (read only)
FLASH_OPTR = 0xFFFFFEAA
  RDP = 0x000000AA: level 0, no read-out protection
  BOR_EN     = 0: BOR off, only the fixed POR/PDR
  BORR_LEV  = 3, BORF_LEV = 3
  nRST_STOP  = 1: Stop entry allowed
  ...
  nBOOT_SEL  = 1: boot from nBOOT0 option bit
  nBOOT0     = 1: nBOOT0 option: main flash
  NRST_MODE = 3 (1 reset input only, 2 GPIO PF2, 3 bidirectional reset)
flash 512 KB, banks 2, pages per bank 128, bank 2 base 0x08040000, latency 0 WS
ECC: no event latched
```

LED: slow blink.

## Driver calls

`FLASH_GetOptionRegister`, `FLASH_GetGeometry`, `FLASH_GetLatency`, `FLASH_GetEcc`.
