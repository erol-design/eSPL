# TIM_BasicIrq

## Description

The basic timer TIM6 generates an update interrupt every 100 ms (PSC 1599, ARR 999 at the
16 MHz APB1 timer clock). The handler checks and clears UIF with the driver and counts the
events; the main loop toggles LD2 on every event and prints once per second how many updates
arrived. The example first shows that `TIM_UpdateInterrupt` refuses to enable the interrupt
while the UIF left by `TIM_GenerateUpdate` is still set (CCL-2 KSM-12), then clears it and
enables the interrupt in the documented order (flag, NVIC pending, enable).

## Hardware

NUCLEO-G431RB, no wiring. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
TIM_BasicIrq: TIM6 update interrupt at 10 Hz, LD2 toggles per update
TIM6 clock 16000000 Hz, PSC 1599, ARR 999
UpdateInterrupt with stale UIF: SPL_ERR_STATE (refused as expected)
t = 1012 ms: 10 updates in the last second (total 10, unexpected entries 0)  OK
t = 2012 ms: 10 updates in the last second (total 20, unexpected entries 0)  OK
```

LD2 blinks at 5 Hz (one toggle per update).

## Driver calls

`RCC_GetClocks`, `RCC_EnablePeriphClock`, `TIM_BaseInit`, `TIM_GenerateUpdate`,
`TIM_UpdateInterrupt`, `TIM_ClearUpdate`, `TIM_UpdatePending`, `TIM_Enable`,
`NVIC_SetIrqPriority`, `NVIC_ClearPending`, `NVIC_Enable`.
