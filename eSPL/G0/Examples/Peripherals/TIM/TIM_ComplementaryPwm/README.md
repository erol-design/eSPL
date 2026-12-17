# TIM_ComplementaryPwm

## Description

TIM1 generates a half-bridge PWM: CH1 on PA8 and the complementary CH1N on PA7, 20 kHz, 30 %
duty, 500 ns dead time. The break input BKIN (PA6, active low) switches both outputs off in
hardware; the console reports the break, and B1 re-enables the outputs once the break input is
released. LOCK level 1 freezes the dead-time and break settings until the next reset.

## Hardware

NUCLEO-G0B1RE. Scope on PA8 (Arduino D7) and PA7 (D11) to see the dead time. Break: connect
PA6 (D12) to GND (internal pull-up keeps it inactive otherwise). Console: ST-LINK virtual COM
port, 115200 8N1.

## Expected result

```
TIM_ComplementaryPwm: TIM1 CH1 PA8 / CH1N PA7, 20 kHz, dead time 500 ns, BKIN PA6
ARR 799, CCR1 240, DTG 8, LOCK 1
outputs ON (MOE = 1)
BREAK: outputs at idle level (MOE = 0); press B1 to restart
break input still active: remove the wire from PA6, press B1 again
outputs ON (MOE = 1)
```

LED: on = outputs enabled, off = stopped by a break.

## Driver calls

`RCC_GpioClockEnable`, `RCC_EnablePeriphClock`, `RCC_GetClocks`, `GPIO_Init`, `TIM_BaseInit`,
`TIM_OutputCompareInit`, `TIM_ComplementaryOutputInit`, `TIM_DeadTimeToDtg`,
`TIM_BreakDeadTimeInit`, `TIM_GetLockLevel`, `TIM_ChannelEnable`, `TIM_ComplementaryEnable`,
`TIM_GenerateUpdate`, `TIM_Enable`, `TIM_ClearFlags`, `TIM_MainOutputEnable`, `TIM_GetFlags`.
