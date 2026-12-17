# FLASH_OptionBytes

## Description

Reads `FLASH_OPTR` and prints every user option field decoded (RDP level, BOR level, reset on
Stop / Standby / Shutdown entry, watchdog modes, BFB2 / DBANK on STM32G47x/G48x, PB4_PUPEN on
STM32G491, boot configuration with the resulting boot source, SRAM parity, CCM SRAM erase, NRST
mode, IRHEN), then the flash geometry, the write protection areas (WRP1A/1B, WRP2A/2B), the
PCROP areas with their addresses, PCROP_RDP, the securable area sizes and BOOT_LOCK, and the
latched ECC event. Read only: no option byte is programmed. Fields that a SKU does not have are
left out at compile time.

The FLASH driver reads only OPTR; the WRP, PCROP and SEC registers are read directly (driver
gap, read only). On STM32G491 the RM0440 field widths (WRP 8 bits, PCROP 16 bits) are used
because the CMSIS header defines them narrower.

## Hardware

NUCLEO-G431RB, no wiring. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

Factory option bytes of a NUCLEO-G431RB (values depend on the board's history):

```
FLASH_OptionBytes: user option bytes (read only)
FLASH_OPTR = 0xFFEFF8AA
  RDP        = 0x000000AA: level 0, no read-out protection
  BOR_LEV    = 0: reset threshold about 1.7 V
  nRST_STOP   = 1: Stop entry allowed
  nRST_STDBY  = 1: Standby entry allowed
  nRST_SHDW   = 1: Shutdown entry allowed
  IWDG_SW     = 1: IWDG started by software
  IWDG_STOP   = 1: IWDG runs in Stop
  IWDG_STDBY  = 1: IWDG runs in Standby
  WWDG_SW     = 1: WWDG started by software
  nBOOT1      = 1: BOOT0 = 1 boots system memory
  SRAM_PE     = 1: SRAM1 / CCM SRAM parity check off
  CCMSRAM_RST = 1: CCM SRAM kept on system reset
  nSWBOOT0    = 1: BOOT0 from the PB8-BOOT0 pin
  nBOOT0      = 1: nBOOT0 option = 1
  NRST_MODE  = 3 (1 reset input only, 2 GPIO PG10, 3 bidirectional reset)
  IRHEN       = 1: internal resets drive NRST low
  boot source: PB8-BOOT0 pin low = main flash, high = system memory
flash 128 KB, banks 1, page 2048 bytes, pages per bank 64
write protection (page 2048 bytes):
  WRP1A pages 63..0: no area
  WRP1B pages 63..0: no area
PCROP (unit 8 bytes):
  PCROP1 offsets 0x00003FFF..0x00000000: no area
  PCROP_RDP   = 0: PCROP areas kept when RDP goes from level 1 to 0
securable area: bank 1 first 0 pages, BOOT_LOCK = 0
ECC: no event latched
```

LED: slow blink.

## Driver calls

`FLASH_GetOptionRegister`, `FLASH_GetGeometry`, `FLASH_GetEcc`.
