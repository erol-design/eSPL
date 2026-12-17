# GPIO_FastToggle

## Description

Toggles PA8 1000 times with the checked `GPIO_Write` and 1000 times with the hot-path accessors
`GPIO_FastSet` / `GPIO_FastReset` (`Inc/stm32g0_fast.h`) and prints the
cost in CPU cycles per high-low pair, measured with SysTick as a free-running cycle counter (the
1 ms tick is restored afterwards). Repeats every 2 s. The result depends on the check level
(printed), the compiler and the optimisation.

## Hardware

NUCLEO-G0B1RE. Optional scope or logic analyser on PA8 (Arduino D7, CN9 pin 8). Console:
ST-LINK virtual COM port, 115200 8N1.

## Expected result

Numbers are illustrative (Arm GCC, MinSizeRel, level 0, 16 MHz):

```
GPIO_FastToggle: checked GPIO_Write vs GPIO_FastSet/Reset on PA8
SYSCLK 16000000 Hz, check level 0
loop only    4007 cycles / 1000
GPIO_Write   40 cycles per pair
GPIO_FastSet 4 cycles per pair (FastSet + FastReset)
```

LED: toggles every 2 s.

## Driver calls

`RCC_GpioClockEnable`, `GPIO_StructInit`, `GPIO_Init`, `GPIO_Write`, `GPIO_FastSet`,
`GPIO_FastReset`, `NVIC_SysTickStop`, `NVIC_SysTickConfig`.
