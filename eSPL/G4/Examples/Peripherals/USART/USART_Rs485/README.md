# USART_Rs485

## Description

USART1 in RS485 mode: the hardware drives the driver-enable output DE (PA12) high from DEAT
before the start bit until DEDT after the last stop bit (here 1 bit time each, 9600 8N1). Without
a transceiver the example checks it itself: it samples the DE pin while sending an 8-byte frame
(low before, high during, low after) and receives its own frame through a jumper, as a
half-duplex bus echoes it. With a transceiver (e.g. MAX3485) connect DE and /RE to PA12, DI to
PC4, RO to PC5.

Shows `USART_DriverEnableConfig` between `USART_InitEx` and `USART_Enable` (UE = 0 fields), no
RTS flow control on the shared RTS/DE pin, the DE pin pull-down for the reset phase, and
`USART_TxComplete` as the point where the line is released.

## Hardware

NUCLEO-G431RB, one jumper: PC4 (Arduino D1, USART1_TX, AF7) to PC5 (Arduino D0, USART1_RX,
AF7). PA12 (morpho connector CN10, AF7 = USART1_RTS_DE) is the DE output; scope it to see the
DEAT / DEDT margins. Console: ST-LINK virtual COM port, 115200 8N1.
Labels checked against UM2505 Rev 7 Table 15 / 16: D1 = PC4 and D0 = PC5 on CN9 (default
solder bridges SB13 / SB19), PA12 = CN10 pin 12. AF7 (USART1_TX / RX / RTS_DE) checked in the
G431 datasheet (DS12589) AF table.

## Expected result

```
USART_Rs485: USART1 DE on PA12, wire PC4 (D1) to PC5 (D0)
DE before frame: 0, during frame high/low samples: 2711 / 0, after frame: 0
echo: 8 of 8 bytes, mismatches 0, rx errors 0
RS485 DE test OK
```

The sample counts depend on the compiler options. Without the jumper: `echo: 0 of 8 bytes` and
`RS485 DE test FAILED`. LED: slow blink = OK, fast blink = failed.

## Driver calls

`RCC_GpioClockEnable`, `GPIO_Init`, `GPIO_Read`, `RCC_EnablePeriphClock`,
`RCC_GetUsartKernelClock`, `USART_InitEx`, `USART_DriverEnableConfig`, `USART_Enable`,
`USART_Ready`, `USART_ErrorFlags`, `USART_ClearErrorFlags`, `USART_ClearTxComplete`,
`USART_TxComplete`, `USART_TryWrite`, `USART_TryRead`.
