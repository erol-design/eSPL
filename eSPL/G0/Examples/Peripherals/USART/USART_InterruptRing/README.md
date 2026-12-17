# USART_InterruptRing

## Description

Console input by interrupt: the USART2 receive interrupt puts every byte into a 64-byte ring
buffer, the main loop takes whole lines out of it. Lost input is always reported: `busy` masks
the interrupt for 2 s (receiver overrun, ORE), `stop` stops reading the ring for 3 s (ring full,
bytes dropped and counted), `stat` prints the counters. The console is re-initialized with
`USART_InitEx` (same 115200 8N1) and the 8-byte RX FIFO where USART2 has one (G07x / G0Bx). The
main loop masks the console interrupt while it prints (the driver's per-instance serialization
duty).

## Hardware

NUCLEO-G0B1RE, no wiring. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
USART_InterruptRing: RX interrupt -> 64-byte ring -> lines
commands: busy, stop, stat
> hello
line 1 (5 chars): hello
> busy
console interrupt masked for 2 s, type now
(type 20 characters quickly, e.g. abcdefghijklmnopqrst)
[input lost] overruns 1, rx errors 0, dropped (ring full) 0
> abcdefgh
(Enter)
line 3 (8 chars): abcdefgh
> stop
ring not read for 3 s, type more than 63 characters now
(paste 100 characters)
[input lost] overruns 1, rx errors 0, dropped (ring full) 37
```

After `busy` only the characters held by the receive FIFO (about 8) arrive and are echoed after
the report; press Enter to end that line before the next command. After `stop` the first 63
characters are in the ring and are echoed after the report (at most 40 per line, the rest is
ignored until Enter). The exact counts depend on how much is typed.

## Driver calls

`USART_Disable`, `RCC_GetUsartKernelClock`, `USART_InitEx`, `USART_FifoConfig`, `USART_Enable`,
`USART_Ready`, `USART_ErrorFlags`, `USART_ClearErrorFlags`, `USART_ITConfig`, `USART_TryRead`,
`USART_TryWrite`, `NVIC_SetIrqPriority`, `NVIC_ClearPending`, `NVIC_Enable`, `NVIC_Disable`.
