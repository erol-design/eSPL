# FDCAN_FastPath

## Description

The FDCAN accessors of `stm32g4_fast.h` in an RX interrupt. FDCAN1 runs in internal loop-back
at 500 kbit/s (kernel clock HSE 24 MHz). The main loop sends 200 classic frames with a sequence
number; the RX FIFO 0 interrupt tests and clears RF0N with `FDCAN_FastReadIrq` /
`FDCAN_FastClearIrq` and drains the FIFO with the checked `FDCAN_TryRead`, checking the sequence.
The handler run time is measured with the DWT cycle counter; the transmit error counter is read
with `FDCAN_FastReadEcr` at the end. On G4 the fast path covers single register accesses only
(IR, PSR, ECR); frame transfer stays in the checked TryRead / TryWrite.

## Hardware

NUCLEO-G431RB (HSE crystal X3 24 MHz), no wiring. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
FDCAN_FastPath: fast IR accessors in the RX ISR, internal loop-back
sent 200, received 200, sequence errors 0, 47 ms
RX ISR cycles min 310 max 690 (SYSCLK 16 MHz), TEC 0
fast path OK
```

Cycle numbers depend on the compiler and the check level. LD2 blinks slowly when every check
passed, fast otherwise.

## Driver calls

`RCC_SetHseBypass`, `RCC_StartOsc`, `RCC_GetOscReady`, `RCC_SetKernelClock`,
`RCC_EnablePeriphClock`, `RCC_GetKernelClock`, `FDCAN_RequestInit`, `FDCAN_InitReady`,
`FDCAN_SetNominalTiming`, `FDCAN_Configure`, `FDCAN_SetStdFilter`, `FDCAN_SetTestMode`,
`FDCAN_LeaveInit`, `FDCAN_ClearIrq`, `FDCAN_IrqEnable`, `FDCAN_IrqLineSelect`,
`FDCAN_IrqLineEnable`, `NVIC_SetIrqPriority`, `NVIC_ClearPending`, `NVIC_Enable`,
`FDCAN_TryWrite`, `FDCAN_TryRead`, `FDCAN_FastReadIrq`, `FDCAN_FastClearIrq`,
`FDCAN_FastReadEcr`. Direct register access (no API): `FDCAN_CONFIG->CKDIV`, DWT cycle counter.
