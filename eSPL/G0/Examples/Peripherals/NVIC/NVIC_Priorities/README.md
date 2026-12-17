# NVIC_Priorities

## Description

TIM14 update (triggered with `TIM_GenerateUpdate`) and EXTI line 2 (software trigger) run with
three priority settings; the handlers write a trace (T/t = TIM14 enter/exit, E/e = EXTI
enter/exit, p = EXTI seen pending inside TIM14) that is compared with the expected order:

| Case | TIM14 | EXTI2_3 | Expected | Meaning |
|---|---|---|---|---|
| A | 3 | 1 | `TEet` | higher priority preempts |
| B | 1 | 3 | `TptEe` | lower priority waits pending |
| C | 2 | 2 | `EeTt` | equal priority: lower IRQ number first |

Cortex-M0+ has 2 priority bits (0..3) and no priority grouping. Priorities are changed only
while both IRQs are disabled (the IPR word is shared by four IRQs). Also prints the SysTick
priority.

## Hardware

NUCLEO-G0B1RE, no wiring. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
NVIC_Priorities: preemption on Cortex-M0+ (2 priority bits)
SysTick priority 3 (CMSIS SysTick_Config sets the lowest)
A: TIM14 low (3), EXTI high (1)
  priorities read back: TIM14 3, EXTI2_3 1
  trace "TEet", expected "TEet"  OK
B: TIM14 high (1), EXTI low (3)
  priorities read back: TIM14 1, EXTI2_3 3
  trace "TptEe", expected "TptEe"  OK
C: both 2, pending together
  priorities read back: TIM14 2, EXTI2_3 2
  trace "EeTt", expected "EeTt"  OK
```

LED: slow blink = all OK, fast blink = an order differed.

## Driver calls

`NVIC_SetIrqPriority`, `NVIC_GetIrqPriority`, `NVIC_Enable`, `NVIC_Disable`,
`NVIC_ClearPending`, `NVIC_GetPending`, `RCC_EnablePeriphClock`, `TIM_BaseInit`,
`TIM_ClearUpdate`, `TIM_UpdateInterrupt`, `TIM_GenerateUpdate`, `EXTI_ClearPending`,
`EXTI_LineConfig`, `EXTI_SoftwareTrigger`.
