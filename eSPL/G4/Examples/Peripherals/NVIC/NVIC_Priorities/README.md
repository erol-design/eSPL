# NVIC_Priorities

## Description

Preemption priority, subpriority and priority grouping of the Cortex-M4 NVIC (4 priority bits),
checked by a trace. EXTI0_IRQn ("X", IRQ 6) and EXTI1_IRQn ("Y", IRQ 7) are raised by
`EXTI_SoftwareTrigger`; the handlers write X / x and Y / y, `p` marks Y still pending at the end
of X, `b` marks Y pending under BASEPRI. Six cases are compared with their expected trace:

| Case | Grouping | Priorities (pre/sub) | Raise | Expected |
|------|----------|----------------------|-------|----------|
| A | 2 | X 2/0, Y 1/0 | X raises Y | `XYyx` (preemption) |
| B | 2 | X 1/3, Y 1/0 | X raises Y | `XpxYy` (subpriority never preempts) |
| C | 2 | X 1/2, Y 1/1 | together, masked | `YyXx` (subpriority orders) |
| D | 2 | X 1/1, Y 1/1 | together, masked | `XxYy` (lower IRQ number first) |
| E | 2 | Y 1/1, BASEPRI = pre 1 | Y in thread | `bYy` (masked until BASEPRI = 0) |
| F | 0 | IPR values of case A | X raises Y | `XpxYy` (no preemption bits) |

Case F shows why the grouping is set once at start-up before any priority: the same IPR values
mean something else after `NVIC_SetGrouping`. The grouping returns to `NVIC_PRIOGROUP_4` (reset)
at the end. The NVIC driver has no BASEPRI API: CMSIS `__set_BASEPRI` is used in case E.

## Hardware

NUCLEO-G431RB, no wiring. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
NVIC_Priorities: preemption, subpriority, grouping (Cortex-M4, 4 bits)
SysTick pre/sub 3/3 (CMSIS SysTick_Config sets the least urgent value)
A: X pre 2, Y pre 1, X raises Y
  grouping 2, X pre/sub 2/0, Y pre/sub 1/0
  trace "XYyx", expected "XYyx"  OK
B: same pre 1, Y sub 0 better, X raises Y
  grouping 2, X pre/sub 1/3, Y pre/sub 1/0
  trace "XpxYy", expected "XpxYy"  OK
C: same pre 1, Y sub 1 better, pending together
  grouping 2, X pre/sub 1/2, Y pre/sub 1/1
  trace "YyXx", expected "YyXx"  OK
D: all equal, pending together
  grouping 2, X pre/sub 1/1, Y pre/sub 1/1
  trace "XxYy", expected "XxYy"  OK
E: BASEPRI at pre 1, Y raised
  grouping 2, X pre/sub 1/1, Y pre/sub 1/1
  trace "bYy", expected "bYy"  OK
F: case A priorities, grouping 0
  grouping 0, X pre/sub 0/8, Y pre/sub 0/4
  trace "XpxYy", expected "XpxYy"  OK
all cases OK
```

LD2 blinks slowly when every case matched, fast otherwise.

## Driver calls

`EXTI_ClearPending`, `EXTI_LineConfig`, `EXTI_SoftwareTrigger`, `NVIC_ClearPending`,
`NVIC_SetGrouping`, `NVIC_GetGrouping`, `NVIC_SetIrqPriority`, `NVIC_GetIrqPriority`,
`NVIC_Enable`, `NVIC_Disable`, `NVIC_GetPending`. Direct (no driver API): CMSIS `__set_BASEPRI`,
`NVIC_EncodePriority`, `NVIC_GetPriorityGrouping`.
