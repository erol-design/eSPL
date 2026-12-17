# SPI_DmaLoopback

## Description

SPI2 master, full duplex, 16-bit frames: 256 frames are moved by DMA in both directions at
2 MHz (DMA1 channel 2 to DR, channel 1 from DR, DMAMUX requests 13 / 12) and compared. Shows
the RM0440 42.5.9 start order (RXDMAEN, both DMA channels on, TXDMAEN, SPE) and stop order (DMA
channels off, `SPI_Enable(0)` until the last frame has left, DMA enables off), the separate
DMA1 / DMAMUX1 clock enables, one length for both channel counters, 16-bit DMA items for 16-bit
frames, the higher DMA priority for reception, and `SPI_GetErrors` after the transfer.

## Hardware

NUCLEO-G431RB, one jumper on the morpho connector CN10: PB15 (SPI2_MOSI, AF5) to PB14
(SPI2_MISO, AF5). PB13 (SPI2_SCK, AF5) is not wired (scope probe optional). Console: ST-LINK
virtual COM port, 115200 8N1. UM2505 Rev 7 Table 16: PB15 = CN10 pin 26, PB14 = CN10 pin 28,
PB13 = CN10 pin 30 (the jumper joins pins 26 and 28). AF5 checked in DS12589.

## Expected result

```
SPI_DmaLoopback: SPI2 16-bit DMA loop-back, wire PB15 (MOSI) to PB14 (MISO)
DMA loop-back OK, 256 frames of 16 bit
```

Without the jumper MISO reads 0 (pull-down):

```
  frame 0 sent 0x0000A55A got 0x00000000
  frame 1 sent 0x0000A45B got 0x00000000
  frame 2 sent 0x0000A758 got 0x00000000
  frame 3 sent 0x0000A659 got 0x00000000
DMA loop-back FAILED, errors: 256 (check the jumper)
```

LED: slow blink = OK, fast blink = failed.

## Driver calls

`RCC_GpioClockEnable`, `GPIO_Init`, `RCC_EnablePeriphClock`, `SPI_Init`, `SPI_DmaConfig`,
`SPI_Enable`, `SPI_GetErrors`, `DMA_Init`, `DMAMUX_SetRequest`, `DMA_ClearFlags`, `DMA_Enable`,
`DMA_Flags`, `DMA_DeInit`.
