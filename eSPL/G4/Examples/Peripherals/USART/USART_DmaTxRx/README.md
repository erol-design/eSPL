# USART_DmaTxRx

## Description

USART1 sends a 200-byte block to itself through one jumper; transmit and receive both run by
DMA (DMA1 channel 2 to TDR, channel 1 from RDR, DMAMUX requests 25 / 24) while the CPU only
counts idle loops. Shows the separate DMA1 and DMAMUX1 clock enables of the G4, the start order
(receive channel first, DMAT only after the transmit channel is enabled), DDRE (a reception error
stops the receive DMA), completion in the per-channel DMA interrupts (TC / HT / TE cleared, GIF
never cleared on a running channel), `USART_TxComplete` for the last stop bit, and the stop order
(DMA channels off before the USART requests).

## Hardware

NUCLEO-G431RB, one jumper: PC4 (Arduino D1, USART1_TX, AF7) to PC5 (Arduino D0, USART1_RX,
AF7). Console: ST-LINK virtual COM port, 115200 8N1.
Labels checked against UM2505 Rev 7 Table 15 / 16: D1 = PC4 and D0 = PC5 on CN9 in the default
solder-bridge setting (SB13 / SB19 on; the console stays on LPUART1 PA2 / PA3, SB17 / SB23).
AF7 checked in the G431 datasheet (DS12589) AF table.

## Expected result

```
USART_DmaTxRx: USART1 TX and RX by DMA, wire PC4 (D1) to PC5 (D0)
received 200 of 200 bytes in 18 ms, CPU idle loops meanwhile: 61234
DMA loop-back OK
```

Without the jumper: `received 0 of 200 bytes in 50 ms ...` and
`DMA loop-back FAILED (check the wire)`. LED: slow blink = OK, fast blink = failed. The idle
loop count depends on the compiler options.

## Driver calls

`RCC_GpioClockEnable`, `GPIO_Init`, `RCC_EnablePeriphClock`, `RCC_GetUsartKernelClock`,
`USART_InitEx`, `USART_DmaConfig`, `USART_Enable`, `USART_Ready`, `USART_ErrorFlags`,
`USART_ClearErrorFlags`, `USART_TxComplete`, `USART_ClearTxComplete`, `DMA_Init`,
`DMAMUX_SetRequest`, `DMA_ClearFlags`, `DMA_Interrupts`, `DMA_Enable`, `DMA_Flags`,
`DMA_Remaining`, `DMA_DeInit`, `NVIC_SetGrouping`, `NVIC_SetIrqPriority`, `NVIC_ClearPending`,
`NVIC_Enable`, `NVIC_Disable`.
