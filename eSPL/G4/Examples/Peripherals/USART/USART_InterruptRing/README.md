# USART_InterruptRing

## Description

USART1 transmits and receives by interrupt through two 128-byte ring buffers, with the 8-frame
hardware FIFOs enabled (`USART_FifoConfig`). A jumper loops USART1 back to itself. First a
self-test pushes 2000 pattern bytes through the TX ring and checks what comes back in the RX
ring; then every character typed on the console is sent out of USART1 and printed when it
returns. B1 prints the counters (overruns, receive errors, bytes dropped because the RX ring was
full, highest RX ring level); any loss is reported as `[input lost]`.

Shows the FIFO setup with UE = 0, stale flags and NVIC pending cleared before the interrupt is
enabled, a bounded handler that captures `USART_ErrorFlags` before clearing them, the TX
interrupt (TXFNF) switched off by the handler when the ring is empty, and the per-instance
serialization duty: the main loop masks the USART1 interrupt around its own `USART_ITConfig`.

## Hardware

NUCLEO-G431RB, one jumper: PC4 (Arduino D1, USART1_TX, AF7) to PC5 (Arduino D0, USART1_RX,
AF7). Console: ST-LINK virtual COM port, 115200 8N1.
Labels checked against UM2505 Rev 7 Table 15 / 16: D1 = PC4 and D0 = PC5 on CN9 in the default
solder-bridge setting (SB13 / SB19 on; the console stays on LPUART1 PA2 / PA3, SB17 / SB23).
AF7 checked in the G431 datasheet (DS12589) AF table.

## Expected result

```
USART_InterruptRing: USART1 TX/RX rings by interrupt + FIFO, wire PC4 (D1) to PC5 (D0)
self-test: sent 2000, received 2000, mismatches 0 in 175 ms
counters: overruns 0, rx errors 0, dropped (ring full) 0, RX ring max fill 2 of 127
ring loop-back OK
type: characters go out of USART1 and come back through the RX ring; B1 = counters
> hello
```

The time and the RX ring max fill are typical values (the fill depends on the main loop speed).
A frame received with a parity, framing or noise error is counted and discarded by the handler,
never delivered as data. Without the jumper: `received 0`, `ring loop-back FAILED (check the jumper)`. LD2 is on after a
passed self-test.

## Driver calls

`RCC_GpioClockEnable`, `GPIO_Init`, `RCC_EnablePeriphClock`, `RCC_GetUsartKernelClock`,
`USART_InitEx`, `USART_FifoConfig`, `USART_Enable`, `USART_Ready`, `USART_ErrorFlags`,
`USART_ClearErrorFlags`, `USART_ITConfig`, `USART_TryRead`, `USART_TryWrite`,
`NVIC_SetGrouping`, `NVIC_SetIrqPriority`, `NVIC_ClearPending`, `NVIC_Enable`, `NVIC_Disable`.
