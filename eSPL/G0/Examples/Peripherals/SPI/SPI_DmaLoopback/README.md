# SPI_DmaLoopback

## Description

SPI2 as master sends 256 frames of 16 bit to itself at 2 MHz, transmit and receive both by DMA
(DMA1 channel 2 to DR, channel 1 from DR, DMAMUX requests 19 / 18). Shows the start and stop
order of RM0444 35.5.9 that the driver documents, 16-bit frames with 16-bit DMA items, a higher
DMA priority for reception, bounded polling of the DMA flags and the SPI error check afterwards.
The Basic example `ex_spi.c` does the same wiring idea byte by byte without DMA on SPI1.

## Hardware

NUCLEO-G0B1RE, one jumper: PB15 (SPI2_MOSI, morpho header) to PB14 (SPI2_MISO, Arduino D6).
PB13 is SCK (morpho header, not wired). Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
SPI_DmaLoopback: SPI2 16-bit DMA loop-back, wire PB15 (MOSI) to PB14 (D6)
DMA loop-back OK, 256 frames of 16 bit
```

Without the jumper every frame reads 0x0000 (MISO pull-down) and the first four mismatches are
printed, then `DMA loop-back FAILED, errors: 256`. LED: slow blink = OK, fast blink = failed.

## Driver calls

`RCC_GpioClockEnable`, `GPIO_Init`, `RCC_EnablePeriphClock`, `SPI_Init`, `SPI_DmaConfig`,
`SPI_Enable`, `SPI_GetErrors`, `DMA_Init`, `DMAMUX_SetRequest`, `DMA_ClearFlags`, `DMA_Enable`,
`DMA_Flags`, `DMA_DeInit`.
