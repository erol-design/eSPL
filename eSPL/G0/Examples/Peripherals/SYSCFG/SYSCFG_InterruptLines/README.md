# SYSCFG_InterruptLines

## Description

EXTI lines 0 and 1 share one NVIC vector (EXTI0_1_IRQn). The handler reads the SYSCFG interrupt
line status register ITLINE5 once and dispatches to the pending source(s). The example raises
line 0, then line 1, then both together (with interrupts masked) by software trigger and prints
what the handler saw in each entry. Before that it prints the memory mapped at address 0
(MEM_MODE), the CFGR2 locks and the SRAM parity flag.

## Hardware

NUCLEO-G0B1RE, no wiring (software trigger only, PA0 / PA1 are not used). Console: ST-LINK
virtual COM port, 115200 8N1.

## Expected result

```
SYSCFG_InterruptLines: one vector, two sources, ITLINE5 dispatch
MEM_MODE 0: main flash at 0x00000000
CFGR2 locks 0x00000000 (set-only, cleared by a system reset)
SRAM parity error flag 0
software trigger EXTI0
entry 1: ITLINE5 = 0x00000001 -> EXTI0
software trigger EXTI1
entry 2: ITLINE5 = 0x00000002 -> EXTI1
software trigger EXTI0 and EXTI1 with interrupts masked
entry 3: ITLINE5 = 0x00000003 -> EXTI0 EXTI1
3 handler entries: OK
```

LED: slow blink = OK, fast blink = unexpected entry count.

## Driver calls

`RCC_EnablePeriphClock`, `SYSCFG_GetMemoryMode`, `SYSCFG_GetLocks`, `SYSCFG_GetParityError`,
`SYSCFG_GetInterruptLineStatus`, `EXTI_ClearPending`, `EXTI_LineConfig`, `EXTI_SoftwareTrigger`,
`NVIC_ClearPending`, `NVIC_SetIrqPriority`, `NVIC_Enable`.
