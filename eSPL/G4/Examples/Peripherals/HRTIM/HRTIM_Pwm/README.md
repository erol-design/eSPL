# HRTIM_Pwm

## Description

HRTIM1 timer A output 1 (PA8) produces a 100 kHz PWM from the high-resolution clock: SYSCLK
170 MHz, CKPSC 0, fHRCK = 32 x 170 MHz = 5.44 GHz (184 ps per step), PER 54400. The output is
set on the period event and reset on CMP1; the duty steps 10 % -> 90 % once per second. CMP1 is
preloaded (PREEN = 1, update on every repetition event), so a new duty starts at a period
boundary. Shows the DLL calibration (bounded poll of DLLRDY, then periodic calibration), the
init order of the driver header and the timer flags as proof that the counter runs.

Needs a SKU with HRTIM1 (NUCLEO-G474RE). On NUCLEO-G431RB the image only prints that it needs
another SKU.

## Hardware

NUCLEO-G474RE. Scope on PA8 (connector label D7: check UM2505). Console: ST-LINK virtual COM
port, 115200 8N1.

Not yet proven on silicon: `HRTIM_SoftwareUpdate` with the counter stopped (preload transfer of
the first PER / CMP1). If it does not transfer, only the first period runs with the reset values
(PER 0xFFDF, CMP1 0 = no reset event, about 12 us); the repetition update (TxREPU, REP 0) loads
PER 54400 / CMP1 at the end of that period. The UPD flag is set by the repetition updates in
either case, so it does not tell the two apart: check the first period on the scope.

## Expected result

```
HRTIM_Pwm: HRTIM1 timer A output 1 on PA8, 100 kHz, 184 ps steps
fHRTIM 170000000 Hz, PER 54400, OENR 0x00000001, flags CMP1 1 REP 1 UPD 1
duty 20 %, CMP1 10880 (high 2000 ns)
duty 30 %, CMP1 16320 (high 3000 ns)
duty 40 %, CMP1 21760 (high 4000 ns)
```

Scope: 10 us period, high time 1 us .. 9 us. On NUCLEO-G431RB:
`HRTIM_Pwm: needs a SKU with HRTIM1 (NUCLEO-G474RE)`.

## Driver calls

`RCC_GetClocks`, `RCC_EnablePeriphClock`, `RCC_AssertPeriphReset`, `RCC_ReleasePeriphReset`,
`RCC_GpioClockEnable`, `GPIO_StructInit`, `GPIO_Init`, `HRTIM_DllCalibrationStart`,
`HRTIM_DllReady`, `HRTIM_DllPeriodic`, `HRTIM_TimerInit`, `HRTIM_SetCompare`,
`HRTIM_SoftwareUpdate`, `HRTIM_OutputConfig`, `HRTIM_OutputEnable`, `HRTIM_CounterEnable`,
`HRTIM_OutputStatus`, `HRTIM_GetFlags`, `HRTIM_ClearFlags`; `Ex_SystemClock170MHz` (board
helper).
