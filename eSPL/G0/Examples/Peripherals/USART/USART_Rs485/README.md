# USART_Rs485

## Description

USART1 in RS485 mode: the hardware drives the driver-enable output DE (PB3) high from DEAT before
the start bit until DEDT after the last stop bit (here 1 bit time each, 9600 8N1). Without a
transceiver the example checks it itself: it samples the DE pin while sending an 8-byte frame
(low before, high during, low after) and receives its own frame through a jumper, as a half-duplex
bus echoes it. With a transceiver (e.g. MAX3485) connect DE and /RE to PB3, DI to PC4, RO to PC5.

## Hardware

NUCLEO-G0B1RE, one jumper: PC4 (Arduino D1, USART1_TX) to PC5 (Arduino D0, USART1_RX).
PB3 (Arduino D3) is the DE output (scope it to see the DEAT / DEDT margins). Console: ST-LINK
virtual COM port, 115200 8N1.

## Expected result

```
USART_Rs485: USART1 DE on PB3 (D3), wire PC4 (D1) to PC5 (D0)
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
