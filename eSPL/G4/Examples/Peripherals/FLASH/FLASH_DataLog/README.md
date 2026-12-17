# FLASH_DataLog

## Description

Append-only record log in the last flash page of the device: each record is one double word
(high word = sequence number, low word = value), programmed once and verified by read-back; a
2 KB page holds 256 records (4 KB: 512). At start-up the page is scanned and the newest record is
printed (a page holding something else is erased first, with a message); one record is appended
per start. A short press of B1 appends a record, a press longer than 1 s fills the page, so the
next append erases the page and restarts at slot 0 with the sequence number continuing.

The page comes from `FLASH_GetGeometry` (page `pages_per_bank - 1`): NUCLEO-G431RB page 63 at
0x0801F800; NUCLEO-G474RE with DBANK = 1 bank 2 page 127 at 0x0807F800 (bank 2 always starts at
0x08040000), with DBANK = 0 page 127 at 0x0807F000 (4 KB). The example reads the image end from
the linker and refuses to run if the image reaches the page, and refuses an active bank swap.
On dual-bank devices the D-cache is off during program / erase (errata ES0430 2.2.2) and the
caches are flushed afterwards; on every device the caches are flushed after an erase (an erase
does not update them). On single-bank devices the CPU stalls during the erase (up to ~40 ms).

Each wrap costs one erase cycle of the page (10 000 guaranteed). A power loss during an erase
loses the history; one during a program can leave a double word with an ECC error whose read in
the start-up scan raises the NMI (not handled in this example).

## Hardware

NUCLEO-G431RB (or NUCLEO-G474RE), no wiring. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

Second start on a NUCLEO-G431RB:

```
FLASH_DataLog: record log in the last flash page
flash 128 KB, 1 bank(s); log page 63 of bank 1 at 0x0801F800, image ends at 0x0800235C
log: 1 of 256 slots used, newest seq 1 value 0xB0070000
append slot 1: seq 2, value 0xB0070001, verify PASS
B1 short: append, B1 > 1 s: fill the page
append slot 2: seq 3, value 0x00001A2B, verify PASS
log: 3 of 256 slots used, newest seq 3 value 0x00001A2B
filling the page
log: 256 of 256 slots used, newest seq 256 value 0x00002F10
page full: erase, restart at slot 0
append slot 0: seq 257, value 0x000031C4, verify PASS
log: 1 of 256 slots used, newest seq 257 value 0x000031C4
```

LED: on while B1 is pressed (debounced).

## Driver calls

`FLASH_ConfigAccelerator`, `FLASH_ResetCaches`, `FLASH_GetGeometry`, `FLASH_GetFlags`,
`FLASH_ClearFlags`, `FLASH_Unlock`, `FLASH_ErasePageStart`, `FLASH_ProgramDoubleWordStart`,
`FLASH_PollOperation`, `FLASH_EndOperation`, `FLASH_Lock`, `RCC_EnablePeriphClock`,
`SYSCFG_GetFlashBankSwap` (dual bank only).
