# I2C_MasterSlave

## Description

I2C1 as controller and I2C2 as target (own address 0x3A) on the same board at 100 kHz. The
controller writes 4 bytes, then reads 4 bytes back; the target answers each received byte + 1.
Both state machines run in one main loop without interrupts: every driver call returns at once
and the hardware stretches SCL while one side waits for the other. Shows the driver's target
sequence (poll address, acknowledge, byte service, STOP), the TXDR flush before a read address
is acknowledged, the controller's final NACK seen as NACKF by the target and cleared, and a time
bound per transfer.

## Hardware

NUCLEO-G0B1RE, two jumpers:

| Controller (I2C1) | Target (I2C2) |
|---|---|
| PB8, Arduino D15, SCL | PB10, morpho header, SCL |
| PB9, Arduino D14, SDA | PB11, Arduino A4, SDA |

The internal pull-ups are on; for anything longer than short jumpers add 4.7 kOhm pull-ups to
3.3 V on SCL and SDA. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
I2C_MasterSlave: I2C1 controller -> I2C2 target 0x3A, wire PB8-PB10, PB9-PB11
target received:   0x00000010 0x00000020 0x00000030 0x00000040
controller read:   0x00000011 0x00000021 0x00000031 0x00000041
controller / target exchange OK
```

Without the wires the address is not acknowledged: the flags of both instances are printed and
the example stops in `Ex_Fatal` (status 5 = HW). LED: slow blink = OK.

## Driver calls

`RCC_GpioClockEnable`, `GPIO_Init`, `RCC_EnablePeriphClock`, `RCC_SetKernelClock`,
`I2C_MasterInit`, `I2C_Start`, `I2C_TryWrite`, `I2C_TryRead`, `I2C_StopDetected`,
`I2C_ClearStop`, `I2C_GetErrors`, `I2C_ClearErrorFlags`, `I2C_TargetInit`,
`I2C_TargetPollAddress`, `I2C_TargetFlushTx`, `I2C_TargetAckAddress`, `I2C_TargetTryRead`,
`I2C_TargetTryWrite`.
