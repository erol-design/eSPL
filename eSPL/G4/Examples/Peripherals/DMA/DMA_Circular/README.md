# DMA_Circular

## Description

Console input received by DMA into a 32-byte circular buffer: DMA1 channel 1 copies every byte
LPUART1 receives (DMAMUX request 34, LPUART1_RX) and starts over at the buffer start; HT and TC
interrupts mark each filled half. The main loop takes the producer position from
`DMA_Remaining`, echoes the new bytes and prints `[HT]` / `[TC]` (every 16 characters). Holding
B1 stops the reader for 3 s: 32 or more characters typed then overwrite unread data, which is
reported. Reception errors (PE / FE / NE / ORE) are captured from the LPUART, because the DMA
only copies RDR. The transmit side stays the polled console of `ex_board.c`.

## Hardware

NUCLEO-G431RB, no wiring. Console: ST-LINK virtual COM port, 115200 8N1 (the terminal is the
data source: type into it).

## Expected result

```
DMA_Circular: console RX by circular DMA (32 bytes, HT / TC every 16)
type; hold B1 to stop reading for 3 s
hello dma circul[HT]ar buffer test 1[TC]23
[overwritten: 40 unread bytes dropped]
```

The last line appears only after B1 was held while 32 or more characters were typed (or
pasted); the number is the exact count of unread bytes at detection (byte total = HT / TC count
x 16 + position from CNDTR, so a lag of 32..47 bytes is caught too). `[HT]` / `[TC]` can show
one character before the 16th / 32nd echo when the byte arrives between the read of the
position and the event check of the same pass.

## Driver calls

`RCC_EnablePeriphClock` (DMA1, DMAMUX1), `DMA_Init`, `DMAMUX_SetRequest`, `DMA_ClearFlags`,
`DMA_Interrupts`, `NVIC_SetGrouping`, `NVIC_SetIrqPriority`, `NVIC_ClearPending`, `NVIC_Enable`,
`DMA_Enable`, `USART_DmaConfig`, `DMA_Flags`, `DMA_Remaining`, `USART_TryWrite`,
`USART_ErrorFlags`, `USART_ClearErrorFlags`, `GPIO_Read` (in `Ex_ButtonPressed`).
