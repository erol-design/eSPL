# PWR_StopWakeup

## Description

The MCU enters Stop 1 and wakes up either from the RTC wake-up timer (LSE, ck_spre 1 Hz, every
5 s; EXTI line 20 -> RTC_WKUP_IRQn) or from B1 (PC13 rising edge; EXTI line 13 ->
EXTI15_10_IRQn). After each wake-up the source and a counter are printed and LD2 is on for 1 s;
then the MCU stops again. Stop entry (SLEEPDEEP + WFI) is done by the example; the console is
drained first, LD2 switched off, and the wake-up flag tested with interrupts masked so no event
is lost between the test and WFI.

## Hardware

NUCLEO-G431RB (LSE crystal X2 fitted), no wiring. Console: ST-LINK virtual COM port,
115200 8N1. Run without a debug session (the connection drops in Stop unless DBG_STOP is set).
ES0431 2.2.8: pressing B1 toggles PC13 and can disturb the LSE slightly.

## Expected result

```
PWR_StopWakeup: Stop 1, wake by RTC (5 s) or B1
entering Stop 1
wake-up 1 by RTC
entering Stop 1
wake-up 2 by B1
entering Stop 1
wake-up 3 by RTC
```

An ammeter in place of the IDD jumper of the Nucleo shows the MCU current drop in Stop 1.

## Driver calls

`RCC_EnablePeriphClock`, `PWR_SetBackupAccess`, `RTC_LSEStart`, `RTC_LSEReady`,
`RTC_ClockConfig`, `RTC_WriteProtectDisable`, `RTC_WakeupDisable`, `RTC_WakeupConfig`,
`RTC_WakeupClearFlag`, `RTC_WakeupEnable`, `RTC_WriteProtectEnable`, `RTC_WakeupFlag`,
`EXTI_SetGpioSource`, `EXTI_ClearPending`, `EXTI_LineConfig`, `EXTI_GetPending`,
`NVIC_SetIrqPriority`, `NVIC_ClearPending`, `NVIC_Enable`, `PWR_SetLowPowerMode`,
`USART_TxComplete` (in `Ex_ConsoleIdle`); CMSIS `SCB->SCR`, `__WFI`, `__ISB`, `__DSB`.
