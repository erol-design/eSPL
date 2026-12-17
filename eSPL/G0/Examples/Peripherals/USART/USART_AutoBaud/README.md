# USART_AutoBaud

## Description

The console measures the terminal's baud rate: after the banner (at 115200) set the terminal to
any rate from 1200 to 115200 Bd, 8N1, and type `U` (0x55). USART2 auto baud mode 3 measures that
character, sets BRR, and the example then prints the result and echoes at the new rate. The user
button B1 starts a new measurement. A failed measurement (ABRE) is reported and the next `U` is
measured again. The console is re-initialized for this (`USART_InitEx`,
`USART_AutoBaudConfig` with UE = 0).

Needs a FULL USART2 (G07x / G0Bx); on G03x / G05x it prints
`USART_AutoBaud: needs a SKU with a FULL USART2 (auto baud)`.

## Hardware

NUCLEO-G0B1RE, no wiring. Console: ST-LINK virtual COM port, start at 115200 8N1.

## Expected result

At 115200:

```
USART_AutoBaud: set the terminal to any rate 1200..115200 8N1, then type U
```

Terminal switched to 9600, `U` typed:

```
auto baud: BRR 0x00000683 -> 9598 Bd. Type, it is echoed; B1 = measure again
> Uhello
```

The LED blinks while the example waits for the `U` and stays on after a measurement.

## Driver calls

`USART_Disable`, `RCC_GetUsartKernelClock`, `USART_InitEx`, `USART_AutoBaudConfig`,
`USART_Enable`, `USART_Ready`, `USART_AutoBaudStatus`, `USART_AutoBaudRequest`,
`USART_ErrorFlags`, `USART_ClearErrorFlags`, `USART_TryRead` (via `Ex_GetChar`),
`USART_TryWrite`.
