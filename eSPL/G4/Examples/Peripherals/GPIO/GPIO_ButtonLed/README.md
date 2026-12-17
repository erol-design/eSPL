# GPIO_ButtonLed

## Description

First program of the series: LD2 blinks at 1 Hz, stays on while B1 is pressed; PA6 follows the
button level; every press and release is printed with its time stamp. Shows the board helpers
(`../../Common/ex_board.c`) and the basic GPIO calls.

## Hardware

NUCLEO-G431RB, no wiring (scope or LED on PA6 = Arduino D12, CN5 pin 5, UM2505 Table 15;
optional). Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
GPIO_ButtonLed: LD2 blinks, B1 keeps it on, PA6 mirrors B1
pressed  at 2731 ms
released at 3012 ms
```

## Driver calls

`RCC_GpioClockEnable`, `GPIO_StructInit`, `GPIO_Init`, `GPIO_Write`, `GPIO_Read` (in
`Ex_ButtonPressed`).
