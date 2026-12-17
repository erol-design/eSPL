# CEC_Ping

## Description

HDMI-CEC polling scan: the board takes logical address 4 (playback device 1) and sends a
header-only polling message to every other logical address 0..14. An ACK means a device owns the
address; NACK (TXACKE) means none does. B1 repeats the scan. Shows listen mode (mandatory, errata
ES0548 2.18.1), the one-byte message start and TX error handling with explicit flag clearing.

## Hardware

NUCLEO-G0B1RE. CEC on **PB10** (AF0, open drain), morpho header only (not on the Arduino
connectors). The internal pull-up keeps an open pin high; then every address answers NACK. To
see ACKs connect the CEC line of an HDMI device (HDMI connector pin 13, GND pin 17) to PB10 and
GND; the HDMI CEC line needs a pull-up to 3.3 V (27 kOhm per HDMI; most TVs provide it).
Keep the line rise time short (errata ES0548 2.18.2: VIH within ~61 us). Console: ST-LINK
virtual COM port, 115200 8N1.

## Expected result

Open pin (no device):

```
CEC_Ping: polling messages from logical address 4, CEC on PB10
  address 0: NACK
  address 1: NACK
  ...
  address 14: NACK
devices found: 0 (press B1 to scan again)
```

With a TV connected, `address 0: ACK`. LED: 2 Hz blink while waiting for B1.

## Driver calls

`RCC_GpioClockEnable`, `GPIO_Init`, `RCC_SetKernelClock`, `RCC_EnablePeriphClock`, `CEC_Disable`,
`CEC_Config`, `CEC_InterruptConfig`, `CEC_Enable`, `CEC_GetFlags`, `CEC_ClearFlags`,
`CEC_StartMessage`, `CEC_TxComplete`.
