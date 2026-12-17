# EXTI_RisingFalling

## Description

B1 (PC13) raises an interrupt on both edges of EXTI line 13. The STM32G4 EXTI has one pending
register for both edges, so the handler only counts and time-stamps the edge. Debounce by
settling time: after 20 ms without an edge the main loop reads the pin once; a level different
from the last accepted one is a press or release (LD2 follows it), all other edges were contact
bounce. The press duration and the bounce count are printed. Shows the SYSCFG clock before
`EXTI_SetGpioSource`, the pending bits (EXTI, NVIC) cleared before unmasking / enabling, the
shared EXTI15_10 handler checking its own line, and the DSB before the handler return
(ES0431 2.1.3: the handler's last stores may still be in the write buffer at the return;
`EXTI_ClearPending` itself reads PR1 back). PC13 edges disturb the LSE (ES0431 2.2.8);
this example does not use the LSE.

## Hardware

NUCLEO-G431RB, no wiring (B1, LD2). Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
EXTI_RisingFalling: press and release B1 (both edges, 20 ms debounce)
pressed
released after 412 ms (2 edges, 0 of them bounce)
pressed
released after 187 ms (7 edges, 3 of them bounce)
```

The edge counts are cumulative since the start. A short contact chatter without a level change
prints `bounce only, level unchanged`.

## Driver calls

`RCC_EnablePeriphClock`, `EXTI_SetGpioSource`, `EXTI_ClearPending`, `EXTI_LineConfig`,
`EXTI_GetPending`, `NVIC_SetGrouping`, `NVIC_SetIrqPriority`, `NVIC_ClearPending`, `NVIC_Enable`,
`GPIO_Read` (in `Ex_ButtonPressed`), `GPIO_Write` (in `Ex_Led`).
