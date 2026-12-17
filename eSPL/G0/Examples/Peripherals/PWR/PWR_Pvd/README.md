# PWR_Pvd

## Description

Programmable voltage detector in PVD_IN mode (PVDRT = 7): the voltage on PB7 is compared with
VREFINT (about 1.2 V), so the detector can be tried without changing the supply. Every crossing
raises an interrupt through EXTI line 16 (both edges); the main loop prints the PVD output and
the edge count, the LED shows PVDO. Needs a SKU with PVD (`SPL_G0_HAS_PVD`; not on the value
line G030/G050/G070/G0B0), else it prints `PWR_Pvd: needs a SKU with PVD`.

## Hardware

NUCLEO-G0B1RE. Potentiometer (for example 10 kOhm) between GND and 3V3, wiper to PB7 (morpho
header). A jumper wire from PB7 to GND or 3V3 works as well. Console:
ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
PWR_Pvd: PVD_IN (PB7) against VREFINT
PB7 above VREFINT (PVDO 0), edges 0
PB7 below VREFINT (PVDO 1), edges 1
PB7 above VREFINT (PVDO 0), edges 2
```

LED: on while PB7 is below VREFINT. A slowly turned potentiometer may give more than one edge
per crossing (noise around the threshold).

## Driver calls

`RCC_EnablePeriphClock`, `RCC_GpioClockEnable`, `GPIO_StructInit`, `GPIO_Init`, `PWR_ConfigPVD`,
`PWR_GetPVDOutput`, `EXTI_ClearPending`, `EXTI_LineConfig`, `EXTI_GetPending`,
`NVIC_ClearPending`, `NVIC_SetIrqPriority`, `NVIC_Enable`.
