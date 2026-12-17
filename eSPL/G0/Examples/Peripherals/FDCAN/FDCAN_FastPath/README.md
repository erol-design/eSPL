# FDCAN_FastPath

## Description

The classic CAN hot path (`Inc/stm32g0_fast.h`) in FDCAN1 internal loop-back at
500 kbit/s: 200 frames sent with `FDCAN_TryWriteClassic`, received in the RX FIFO 0 interrupt
with `FDCAN_TryReadClassic` and the `stm32g0_fast.h` accessors `FDCAN_FastReadIrq` /
`FDCAN_FastClearIrq`, sequence numbers checked. Then one CAN FD frame shows that
`FDCAN_TryReadClassic` refuses it with `SPL_ERR_UNSUPPORTED` (status 6) and leaves it in the FIFO
for `FDCAN_TryRead` instead of truncating it.

## Hardware

NUCLEO-G0B1RE, no wiring (internal loop-back, no pins). Kernel clock PCLK = HSI16 16 MHz.
Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
FDCAN_FastPath: classic CAN hot path, internal loop-back, 500 kbit/s
sent 200, received 200, sequence errors 0, 50 ms
FD frame: TryReadClassic status 6 (UNSUPPORTED, frame kept)
FD frame: TryRead len 16
fast path OK
```

The time is about 50 ms (200 frames of ~0.24 ms each). LED: slow blink = all OK, fast blink = a
check failed.

## Driver calls

`RCC_SetKernelClock`, `RCC_EnablePeriphClock`, `RCC_GetKernelClock`, `FDCAN_RequestInit`,
`FDCAN_InitReady`, `FDCAN_SetNominalTiming`, `FDCAN_Configure`, `FDCAN_SetStdFilter`,
`FDCAN_SetTestMode`, `FDCAN_LeaveInit`, `FDCAN_ClearIrq`, `FDCAN_IrqEnable`,
`FDCAN_IrqLineSelect`, `FDCAN_IrqLineEnable`, `FDCAN_TryWriteClassic`, `FDCAN_TryReadClassic`,
`FDCAN_FastReadIrq`, `FDCAN_FastClearIrq`, `FDCAN_TryWrite`, `FDCAN_TryRead`,
`NVIC_SetIrqPriority`, `NVIC_ClearPending`, `NVIC_Enable`, `NVIC_Disable`.
