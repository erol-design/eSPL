# CRC_Polynomials

## Description

Computes CRC-8, CRC-16/MODBUS and CRC-16/CCITT-FALSE of `123456789` with the CRC unit and
compares each with its standard check value. Shows how `CRC_Config` switches polynomial size,
init value and bit reversal between computations.

## Hardware

NUCLEO-G0B1RE, no wiring. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
CRC_Polynomials: three CRC standards of 123456789
CRC-8         = 0x000000F4  OK
CRC-16/MODBUS = 0x00004B37  OK
CRC-16/CCITT  = 0x000029B1  OK
```

LED: slow blink = all OK, fast blink = a check failed.

## Driver calls

`RCC_EnablePeriphClock`, `CRC_Config`, `CRC_Feed8`, `CRC_GetResult`.
