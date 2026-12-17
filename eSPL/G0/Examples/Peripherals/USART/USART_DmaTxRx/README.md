# USART_DmaTxRx

## Description

USART1 sends a 200-byte block to itself with one wire; transmit and receive both run by DMA
(DMA1 channel 2 to TDR, channel 1 from RDR, DMAMUX requests 51 / 50) while the CPU only counts
idle loops. Shows the start order (receive channel first, DMAT only after the transmit channel is
ready), DDRE (a reception error stops the receive DMA), completion in the DMA interrupts,
`USART_TxComplete` for the last stop bit, and the stop order (DMA off before the USART requests).

## Hardware

NUCLEO-G0B1RE, one jumper: PC4 (Arduino D1, USART1_TX) to PC5 (Arduino D0, USART1_RX).
Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
USART_DmaTxRx: USART1 TX and RX by DMA, wire PC4 (D1) to PC5 (D0)
received 200 of 200 bytes in 18 ms, CPU idle loops meanwhile: 61234
DMA loop-back OK
```

Without the jumper: `received 0 of 200 bytes ...` and `DMA loop-back FAILED (check the wire)`.
LED: slow blink = OK, fast blink = failed. The idle loop count depends on the compiler options.

## Driver calls

`RCC_GpioClockEnable`, `GPIO_Init`, `RCC_EnablePeriphClock`, `RCC_GetUsartKernelClock`,
`USART_InitEx`, `USART_DmaConfig`, `USART_Enable`, `USART_Ready`, `USART_ErrorFlags`,
`USART_ClearErrorFlags`, `USART_TxComplete`, `USART_ClearTxComplete`, `DMA_Init`,
`DMAMUX_SetRequest`, `DMA_ClearFlags`, `DMA_Interrupts`, `DMA_Enable`, `DMA_Flags`,
`DMA_Remaining`, `DMA_DeInit`, `NVIC_SetIrqPriority`, `NVIC_ClearPending`, `NVIC_Enable`.
