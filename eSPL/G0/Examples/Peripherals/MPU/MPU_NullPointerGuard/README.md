# MPU_NullPointerGuard

## Description

Address 0x00000000 aliases the boot memory, so a NULL read on STM32G0 silently returns the
initial stack pointer. The example shows that, moves the vector table to 0x08000000 (VTOR), then
makes 0x00000000..0x00000FFF a no-access MPU region (privileged default map for the rest). Press
B1 and the program reads through a NULL pointer: the HardFault handler prints the stacked PC and
LR of the faulting code and stops with a fast LED blink. Cortex-M0+ has no MemManage fault and
no fault address register: the stacked PC is the clue (look it up in the map file or the
disassembly).

## Hardware

NUCLEO-G0B1RE, no wiring. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
MPU_NullPointerGuard: NULL reads trap with the MPU
MPU off: *(0x00000000) = 0x200..... (initial SP), *(0x00000004) = 0x080..... (reset vector)
MPU regions: 8
MPU on: 0x00000000..0x00000FFF no access
press B1 to read through a NULL pointer
reading *NULL ...

HardFault: stacked PC 0x080....., LR 0x080.....
(look the PC up in the map / disassembly: the NULL read)
```

The initial SP is the end of RAM (0x20024000) with the GCC template linker script and the end
of the startup STACK section with Keil.

LED: slow blink while waiting, fast blink after the fault (press the reset button B2 to restart).

## Driver calls

`MPU_GetRegionCount`, `MPU_Disable`, `MPU_ConfigRegion`, `MPU_Enable`, `MPU_IsEnabled`.
