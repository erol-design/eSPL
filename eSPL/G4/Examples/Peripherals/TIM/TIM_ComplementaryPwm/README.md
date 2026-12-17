# TIM_ComplementaryPwm

## Description

TIM1 generates a half-bridge PWM: CH1 on PA8 and the complementary CH1N on PA7, 20 kHz, 30 %
duty, 500 ns dead time on both edges. The break input BKIN (PA6, active low) switches both
outputs to their idle level (low) in hardware; the console reports the break, and B1 re-enables
the outputs once the break input is released (AOE = 0: no automatic restart).

Order shown: TIM1 reset through RCC, `TIM_BreakDeadTimeInit` as the first BDTR write (LOCK
level 1 freezes dead time and break settings until the next reset), time base and channels,
`TIM_ComplementaryEnable` (refused without dead time), counter start, then
`TIM_MainOutputEnable`, which reports `SPL_ERR_HW` while the break input is still active.

## Hardware

NUCLEO-G431RB. Scope on PA8 and PA7 to see the dead time. Break: connect PA6 to GND (the
internal pull-up keeps it inactive otherwise). Connector labels D7 / D11 / D12: check UM2505. Console: ST-LINK virtual
COM port, 115200 8N1.

## Expected result

```
TIM_ComplementaryPwm: TIM1 CH1 PA8 / CH1N PA7, 20 kHz, dead time 500 ns, BKIN PA6
ARR 799, CCR1 240, DTG 8, LOCK 1
outputs ON (MOE = 1)
BREAK: outputs at idle level (MOE = 0); press B1 to restart
break input still active: remove the wire from PA6, press B1 again
outputs ON (MOE = 1)
```

Scope: 50 us period, CH1 high about 14.5 us, CH1N high about 34.5 us, 500 ns gap at both
edges, never both high. LD2: on = outputs enabled, off = stopped by a break.

## Driver calls

`RCC_GpioClockEnable`, `RCC_EnablePeriphClock`, `RCC_AssertPeriphReset`,
`RCC_ReleasePeriphReset`, `RCC_GetClocks`, `GPIO_StructInit`, `GPIO_Init`, `TIM_DeadTimeToDtg`,
`TIM_BreakDeadTimeInit`, `TIM_GetLockLevel`, `TIM_BaseInit`, `TIM_CounterInit`,
`TIM_OutputCompareInit`, `TIM_ComplementaryOutputInit`, `TIM_GenerateUpdate`,
`TIM_ChannelEnable`, `TIM_ComplementaryEnable`, `TIM_ClearUpdate`, `TIM_Enable`,
`TIM_ClearFlags`, `TIM_MainOutputEnable`, `TIM_GetFlags`.
