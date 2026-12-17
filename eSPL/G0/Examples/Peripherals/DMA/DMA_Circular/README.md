# DMA_Circular

## Description

Console reception by circular DMA: DMA1 channel 1 copies every byte USART2 receives into a
32-byte buffer and starts over at its beginning (DMAMUX request 52, USART2_RX). The half-transfer
and transfer-complete interrupts count each filled half; the main loop takes the new bytes by the
producer position from `DMA_Remaining`, echoes them and shows `[HT]` / `[TC]` every 16 typed
characters. Holding B1 stops the reader for 3 s: more than 32 characters typed meanwhile
overwrite unread data, which is detected from the HT / TC count and reported. Reception errors
are read from the USART (the DMA does not see them). Only the receive side of the console moves
to DMA; transmission stays the polled `Ex_Print`.

## Hardware

NUCLEO-G0B1RE, no wiring. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

Typing `abcdefghijklmnopqrstuvwxyz0123456789`:

```
DMA_Circular: console RX by circular DMA (32 bytes, HT / TC every 16)
type; hold B1 to stop reading for 3 s
abcdefghijklmnop[HT]qrstuvwxyz012345[TC]6789
```

Holding B1 and pasting 60 characters: `[overwritten: about 60 unread bytes dropped]` (all of them:
28 were overwritten, and the last 32 cannot be told from an empty buffer, so the reader skips
them too; it then goes on with new input). The number depends on the amount pasted; a lag
between 32 and 47 bytes is not always detected, because the HT / TC count only gives a lower
bound (in steps of 16) of the received bytes.

## Driver calls

`RCC_EnablePeriphClock`, `DMA_Init`, `DMAMUX_SetRequest`, `DMA_ClearFlags`, `DMA_Interrupts`,
`DMA_Enable`, `DMA_Flags`, `DMA_Remaining`, `USART_DmaConfig`, `USART_TryWrite`,
`USART_ErrorFlags`, `USART_ClearErrorFlags`, `NVIC_SetIrqPriority`, `NVIC_ClearPending`,
`NVIC_Enable`.
