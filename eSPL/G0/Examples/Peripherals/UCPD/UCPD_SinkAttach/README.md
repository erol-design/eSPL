# UCPD_SinkAttach

## Description

USB Type-C attach detection as a sink with UCPD1: Rd on both CC lines, the CC voltage states are
polled and debounced (attach 120 ms, detach 20 ms), and the attach is printed with the cable
orientation (CC1 / CC2) and the current the source advertises with Rp (default USB, 1.5 A,
3.0 A). No USB PD messages.

## Hardware

NUCLEO-G0B1RE has **no Type-C receptacle on the UCPD pins**. Wire a USB Type-C receptacle
breakout: CC1 -> **PA8** (UCPD1_CC1, Arduino D7), CC2 -> **PB15** (UCPD1_CC2, morpho header),
GND -> GND. **Do not connect VBUS** to the board: the source turns 5 V on after the
attach. The STM32 provides Rd internally; a TCPP01-style protection is recommended in a product.
Then plug in a charger or a PC port. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
UCPD_SinkAttach: UCPD1 sink, CC1 PA8 / CC2 PB15
detached
attached on CC1, source offers 3.0 A (CC1 3, CC2 0)
detached
attached on CC2, source offers default USB (CC1 0, CC2 1)
```

LED: on while attached.

## Driver calls

`RCC_GpioClockEnable`, `GPIO_Init`, `RCC_EnablePeriphClock`, `UCPD_Disable`, `UCPD_Config`,
`UCPD_Enable`, `UCPD_TypeCConfig`, `UCPD_Strobe`, `UCPD_GetCcState`.
