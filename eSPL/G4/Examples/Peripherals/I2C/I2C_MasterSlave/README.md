# I2C_MasterSlave

## Description

I2C1 as controller and I2C3 as target (own address 0x3A) on the same board, 100 kHz, both served
from one main loop without interrupts (SCL stretching lets one side wait for the other). The
controller writes 4 bytes, then reads 4 bytes back; the target answers each received byte + 1.
Shows the target sequence (`I2C_TargetPollAddress`, `I2C_TargetAckAddress`, byte services,
STOP), the TXDR flush before a read address is acknowledged, the controller's final NACK seen as
NACKF on the target side, AUTOEND transfers, and one time bound per transfer.

On a SKU without I2C3 (G411) the example only prints
`I2C_MasterSlave: needs a SKU with I2C3 (NUCLEO-G431RB)`.

## Hardware

NUCLEO-G431RB, two jumpers on the morpho connectors (pins of the bench test T39):

| Controller I2C1 | Target I2C3 |
|---|---|
| PA15 SCL (AF4) | PC8 SCL (AF8) |
| PB7 SDA (AF4) | PC9 SDA (AF8) |

The internal pull-ups are used. They are weak (about 40 kOhm each, 20 kOhm per line with both
sides on): enough only for two short jumpers at 100 kHz (rise time about 0.4 us for 25 pF, limit
1 us). A real bus needs external 2.2..4.7 kOhm pull-ups to 3.3 V. Morpho positions (UM2505
Rev 7 Table 16): PA15 = CN7 pin 17 (SB7), PB7 = CN7 pin 21, PC8 = CN10 pin 2, PC9 = CN10 pin 1.
PA15 is also the JTDI line of the MIPI10 connector (SB9); with SWD this does not matter. AF4 /
AF8 checked in DS12589. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
I2C_MasterSlave: I2C1 controller -> I2C3 target 0x3A, wire PA15-PC8, PB7-PC9
target received:   0x00000010 0x00000020 0x00000030 0x00000040
controller read:   0x00000011 0x00000021 0x00000031 0x00000041
controller / target exchange OK
```

Without the jumpers the address is not acknowledged:
`controller: NACK or arbitration lost: I2C1 flags 0x00000010, ...` and a stop in `Ex_Fatal`
(status 5 = HW). LED: slow blink = OK, fast blink = failed.

## Driver calls

`RCC_GpioClockEnable`, `GPIO_Init`, `RCC_SetKernelClock`, `RCC_EnablePeriphClock`,
`I2C_MasterInit`, `I2C_TargetInit`, `I2C_Start`, `I2C_TryWrite`, `I2C_TryRead`,
`I2C_StopDetected`, `I2C_ClearStop`, `I2C_TargetPollAddress`, `I2C_TargetFlushTx`,
`I2C_TargetAckAddress`, `I2C_TargetTryRead`, `I2C_TargetTryWrite`, `I2C_GetErrors`,
`I2C_ClearErrorFlags`.
