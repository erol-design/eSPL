# LPTIM_StopWakeup

## Description

The MCU sleeps in Stop 1 mode; LPTIM1, clocked by the LSI (/32, ARR 999, about 1 s), raises its
autoreload-match interrupt and wakes the MCU through EXTI line 37 (direct line). After each
wake-up LD2 toggles and a counter is printed, then the MCU stops again.

Shows the LPTIM order forced by the driver and errata ES0431 2.9.2 (ARR with ENABLE = 1 and
IER = 0, IER with ENABLE = 0: Init -> Enable -> ARR + SyncStatus -> Disable -> clear flags ->
InterruptConfig -> Enable -> Start), the flag clear inside the ISR only, and the caller's Stop
entry: console drained, SLEEPDEEP, WFI with interrupts masked, ISB after WFI.

## Hardware

NUCLEO-G431RB, no wiring. Run it without a debug session (the debug connection drops in Stop
unless DBGMCU DBG_STOP is set). Console: ST-LINK virtual COM port, 115200 8N1. An ammeter in
place of the IDD jumper (UM2505) shows the current drop between the wake-ups.

## Expected result

```
LPTIM_StopWakeup: Stop 1, LPTIM1 (LSI) wakes the MCU about every second
wake-up 1
wake-up 2
wake-up 3
```

One line about every second (LSI tolerance: 0.94 to 1.08 s); LD2 toggles with each line.

## Driver calls

`RCC_EnablePeriphClock`, `RCC_StartOsc`, `RCC_GetOscReady`, `RCC_SetKernelClock`, `LPTIM_Init`,
`LPTIM_Enable`, `LPTIM_SetAutoReload`, `LPTIM_SyncStatus`, `LPTIM_Disable`, `LPTIM_ClearFlags`,
`LPTIM_InterruptConfig`, `LPTIM_Start`, `LPTIM_GetFlags`, `EXTI_LineConfig`,
`NVIC_SetIrqPriority`, `NVIC_ClearPending`, `NVIC_Enable`, `PWR_SetLowPowerMode`.
