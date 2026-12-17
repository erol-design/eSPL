# FLASH_DataLog

## Description

Append-only record log in one reserved 2 KB page: each record is one double word (sequence
number + value), 256 records per page. At start-up the page is scanned and the newest record is
printed; one record is appended per start. A short press of B1 appends a record, a press longer
than 1 s fills the page, so the next append erases the page and restarts at slot 0 with the
sequence number continuing. Every record is verified after programming.

The log uses the second-to-last page of the last bank (STM32G0B1RE: page 126 of bank 2,
0x0807F000); Basic/ex_flash.c uses the last page. On dual-bank devices without bank swap the
code runs from bank 1, so erasing the log page does not stall the CPU. Each wrap costs one erase
cycle of the page (10 000 guaranteed). A power loss during an erase loses the history; one during
a program can leave a double word with an ECC double error, and its read in the start-up scan
raises the NMI (not handled in this example).

## Hardware

NUCLEO-G0B1RE, no wiring. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
FLASH_DataLog: record log in one flash page
log page 126 of bank 2 at 0x0807F000
log: 3 of 256 slots used, newest seq 3 value 0xB0070002
append slot 3: seq 4, value 0xB0070003
B1 short: append, B1 > 1 s: fill the page
append slot 4: seq 5, value 0x00001A2B
log: 5 of 256 slots used, newest seq 5 value 0x00001A2B
filling the page
log: 256 of 256 slots used, newest seq 256 value 0x00002F10
page full: erase, restart at slot 0
append slot 0: seq 257, value 0x000031C4
log: 1 of 256 slots used, newest seq 257 value 0x000031C4
```

LED: on while B1 is pressed (debounced).

## Driver calls

`FLASH_GetGeometry`, `FLASH_GetFlags`, `FLASH_ClearFlags`, `FLASH_Unlock`,
`FLASH_ErasePageStart`, `FLASH_ProgramDoubleWordStart`, `FLASH_PollOperation`,
`FLASH_EndOperation`, `FLASH_Lock`.
