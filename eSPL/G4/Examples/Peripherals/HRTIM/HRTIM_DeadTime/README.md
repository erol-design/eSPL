# HRTIM_DeadTime

## Description

HRTIM1 timer A drives a half bridge: output 1 on PA8 (high side) and its complement output 2 on
PA9 (low side), 100 kHz, 30 % duty, 100 ns dead time on both edges (DTPRSC 3, 17 steps of
5.88 ns). B1 switches both outputs to IDLE (both low, the safe level) and back to RUN.

Shows the dead-time configuration with the timer stopped and the outputs disabled, and the
RM0440 28.3.24 start order: outputs enabled, output state forced by software into the
complementary state (output 1 inactive, output 2 active = low side on), then the counter start.

Needs a SKU with HRTIM1 (NUCLEO-G474RE). On NUCLEO-G431RB the image only prints that it needs
another SKU.

## Hardware

NUCLEO-G474RE. Scope on PA8 and PA9 (connector labels D7 / D8: check UM2505). Console:
ST-LINK virtual COM port, 115200 8N1.

Order note: RM0440 28.3.24 says the outputs enter RUN in the inactive state and the software
force (SST / SRT) puts them in the complementary state "as soon as the RUN mode is entered"; the
example therefore enables the outputs first, then forces (the driver header usage line). The
`HRTIM_OutputEnable` caller line of the header says the opposite (force first); not settled on
silicon. Both orders are safe here: after the enable both outputs are low. If the forced reset
of an already inactive reference is not taken as a transition, PA9 simply stays low until the
first CMP1 event (about 3 us after the counter start) instead of going high at once.

## Expected result

```
HRTIM_DeadTime: timer A CHA1 PA8 / CHA2 PA9, 100 kHz, 30 %, dead time 100 ns; B1 = RUN / IDLE
PER 54400, CMP1 16320, dead time 17 x tHRTIM (DTPRSC 3)
outputs RUN, OENR 0x00000003
outputs IDLE (both low), OENR 0x00000000
outputs RUN, OENR 0x00000003
```

Scope: 10 us period, PA8 high about 2.9 us, PA9 high about 6.9 us, a 100 ns gap at both edges,
never both high. LD2: on = RUN, off = IDLE. On NUCLEO-G431RB:
`HRTIM_DeadTime: needs a SKU with HRTIM1 (NUCLEO-G474RE)`.

## Driver calls

`RCC_GetClocks`, `RCC_EnablePeriphClock`, `RCC_AssertPeriphReset`, `RCC_ReleasePeriphReset`,
`RCC_GpioClockEnable`, `GPIO_StructInit`, `GPIO_Init`, `HRTIM_DllCalibrationStart`,
`HRTIM_DllReady`, `HRTIM_DllPeriodic`, `HRTIM_TimerInit`, `HRTIM_SetCompare`,
`HRTIM_OutputConfig`, `HRTIM_DeadTimeConfig`, `HRTIM_OutputEnable`, `HRTIM_ForceOutput`,
`HRTIM_CounterEnable`, `HRTIM_OutputStatus`, `HRTIM_OutputDisable`; `Ex_SystemClock170MHz`
(board helper).
