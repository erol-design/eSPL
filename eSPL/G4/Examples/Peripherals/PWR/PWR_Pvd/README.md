# PWR_Pvd

## Description

Programmable voltage detector on the external input PVD_IN (PB7), compared with VREFINT (about
1.2 V). Every crossing raises the PVD interrupt (EXTI line 16, both edges, PVD_PVM_IRQn); the
main loop prints the PVD output level and the edge count, and LD2 shows the level (on = below).
The VDD thresholds (levels 0..6) work the same way for a real brown-out warning.

## Hardware

NUCLEO-G431RB. Potentiometer between 3.3 V and GND with the wiper on PB7 (morpho CN7 pin 21: check
UM2505), or a wire that connects PB7 to GND or 3.3 V. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
PWR_Pvd: PVD_IN (PB7) against VREFINT
PB7 below VREFINT (PVDO 1), edges 0
PB7 above VREFINT (PVDO 0), edges 1
PB7 below VREFINT (PVDO 1), edges 2
```

A slowly turned potentiometer can produce several edges per crossing (no hysteresis filter in
the example); each one is counted.

## Driver calls

`RCC_EnablePeriphClock`, `RCC_GpioClockEnable`, `GPIO_StructInit`, `GPIO_Init`,
`PWR_ConfigPVD`, `PWR_GetPVDOutput`, `EXTI_ClearPending`, `EXTI_LineConfig`, `EXTI_GetPending`,
`NVIC_SetIrqPriority`, `NVIC_ClearPending`, `NVIC_Enable`.
