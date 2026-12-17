# USART_AutoBaud

## Description

USART1 measures the baud rate of a sender by itself (auto baud mode 3, 0x55 frame). USART3 plays
a device with an unknown rate: for each rate of a table (1200, 9600, 57600, 115200, 460800,
921600 Bd) it sends one `U` (0x55) and then a 16-byte text; USART1 sets BRR from the `U`,
receives the `U` and the text at the measured rate and compares them. The last table entry,
1.6 MBd, is outside the measurable range (bit time below 16 kernel clocks) and must be reported
as failed measurement. B1 runs the table again. On a SKU without USART3 (G411) the example only
prints `USART_AutoBaud: needs a SKU with USART3 (NUCLEO-G431RB)`.

SYSCLK runs at 170 MHz for fast polling; both USART kernel clocks are HSI16 (range 245 Bd ..
1 MBd with x16 oversampling). Shows `USART_AutoBaudConfig` with UE = 0, the receiver drained
before `USART_AutoBaudRequest`, a bounded `USART_AutoBaudStatus` poll, the ABRE path (flags
captured and cleared, bad frame read out and discarded) and the measured BRR read back (direct
register read: the driver has no BRR getter).

## Hardware

NUCLEO-G431RB, one jumper: PB10 (Arduino D6, USART3_TX, AF7) to PC5 (Arduino D0, USART1_RX,
AF7). Console: ST-LINK virtual COM port, 115200 8N1.
Labels checked against UM2505 Rev 7 Table 15: D6 = PB10 (CN9 pin 7), D0 = PC5 (CN9 pin 1,
default solder bridge SB19). AF7 checked in the G431 datasheet (DS12589) AF table.

## Expected result

```
USART_AutoBaud: USART3 sends at a table of rates, USART1 measures them; wire PB10 (D6) to PC5 (D0)
sender 1200 Bd: BRR 13333 -> 1200 Bd, U ok, text 16/16  OK
sender 9600 Bd: BRR 1667 -> 9598 Bd, U ok, text 16/16  OK
sender 57600 Bd: BRR 278 -> 57553 Bd, U ok, text 16/16  OK
sender 115200 Bd: BRR 139 -> 115107 Bd, U ok, text 16/16  OK
sender 460800 Bd: BRR 35 -> 457142 Bd, U ok, text 16/16  OK
sender 921600 Bd: BRR 17 -> 941176 Bd, U ok, text 16/16  OK
sender 1600000 Bd: auto baud error (ABRE), flags 0x00000002  (out of range: expected)
auto baud OK
B1 = run again
```

The measured BRR is the sender's own divider (both run from HSI16), so 921600 Bd shows the
sender's real rate 941176 Bd. The measured BRR can differ from these values by one count (the
measurement is not verified on hardware yet). Without the jumper every in-range round reports
`no measurement within 50 ms  FAILED` and the result is `auto baud FAILED (check the jumper)`.
LED: slow blink = OK, fast blink = failed.

## Driver calls

`RCC_SetKernelClock`, `RCC_EnablePeriphClock`, `RCC_GetUsartKernelClock`,
`RCC_GpioClockEnable`, `GPIO_Init`, `USART_InitEx`, `USART_AutoBaudConfig`, `USART_Enable`,
`USART_Ready`, `USART_Disable`, `USART_AutoBaudRequest`, `USART_AutoBaudStatus`,
`USART_ErrorFlags`, `USART_ClearErrorFlags`, `USART_TryRead`, `USART_TryWrite`; board helper
`Ex_SystemClock170MHz`.
