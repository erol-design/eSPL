# CRC_Polynomials

## Description

One CRC unit, six catalogue algorithms: CRC-8/SMBUS, CRC-8/MAXIM, CRC-16/MODBUS,
CRC-16/CCITT-FALSE, CRC-32/ISO-HDLC and CRC-32/MPEG-2 of the ASCII string `123456789`. Each
hardware result is compared with the published check value and with a bitwise software model of
the same parameters. Shows the polynomial size, init value, input reversal (`CRC_REV_IN_BYTE`),
output reversal (`rev_out`), the final XOR done in software (the unit has none), and the byte
order of 32-bit feeds (first stream byte in bits 31:24): CRC-32/ISO-HDLC computed with two
`CRC_Feed32` plus one `CRC_Feed8` gives the same result as nine `CRC_Feed8`, also after
`CRC_Reset`. A mismatch prints FAIL and stops in `Ex_Fatal`.

## Hardware

NUCLEO-G431RB, no wiring. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
CRC_Polynomials: six CRC algorithms of "123456789"
CRC-8/SMBUS        = 0x000000F4 (check 0x000000F4, software 0x000000F4)  PASS
CRC-8/MAXIM        = 0x000000A1 (check 0x000000A1, software 0x000000A1)  PASS
CRC-16/MODBUS      = 0x00004B37 (check 0x00004B37, software 0x00004B37)  PASS
CRC-16/CCITT-FALSE = 0x000029B1 (check 0x000029B1, software 0x000029B1)  PASS
CRC-32/ISO-HDLC    = 0xCBF43926 (check 0xCBF43926, software 0xCBF43926)  PASS
CRC-32/MPEG-2      = 0x0376E6E7 (check 0x0376E6E7, software 0x0376E6E7)  PASS
CRC-32/ISO-HDLC Feed32 x2 + Feed8  = 0xCBF43926 (check 0xCBF43926, software 0xCBF43926)  PASS
same after CRC_Reset               = 0xCBF43926 (check 0xCBF43926, software 0xCBF43926)  PASS
all PASS
```

LED: slow blink after all checks passed.

## Driver calls

`RCC_EnablePeriphClock`, `CRC_Config`, `CRC_Feed8`, `CRC_Feed32`, `CRC_GetResult`,
`CRC_Reset`.
