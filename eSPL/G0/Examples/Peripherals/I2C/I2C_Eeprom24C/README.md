# I2C_Eeprom24C

## Description

Page write and read-back of a 24Cxx serial EEPROM at 0x50 on I2C1, 100 kHz. The example reads
the page at 0x80 (aligned for every page size up to 128 bytes), adds 0x11 to every byte, writes
the page, waits for the internal write cycle by ACK polling (bounded by 10 ms), reads the page
again and compares; each reset writes new values.
Shows a random read (write address without STOP, repeated START, read with AUTOEND), a page
write that stays inside one page, and ACK polling where a NACK is the expected "busy" answer.
Default part 24C02 (1 address byte, 8-byte page); for 24C32..24C512 set `EE_ADDR_BYTES 2U` and
`EE_PAGE` to the page size in `main.c`.

## Hardware

NUCLEO-G0B1RE and a 24Cxx EEPROM (module) at 3.3 V: SCL to PB8 (Arduino D15), SDA to PB9
(Arduino D14), A0..A2 and WP to GND. Pull-ups 4.7 kOhm (usually on the module). Console: ST-LINK
virtual COM port, 115200 8N1.

## Expected result

First run on an erased 24C02 (example):

```
I2C_Eeprom24C: 24Cxx at 0x50 on I2C1 (PB8 SCL, PB9 SDA), page write + read
write cycle: 21 NACKed polls, about 4 ms
before:  FF FF FF FF FF FF FF FF
written: 10 10 10 10 10 10 10 10
read:    10 10 10 10 10 10 10 10
EEPROM page write OK
```

Without an EEPROM: `read address: no ACK, flags 0x00000010 (check wiring, A0..A2, VCC)` and a
stop in `Ex_Fatal` (status 5 = HW). LED: slow blink = OK, fast blink = failed.

## Driver calls

`RCC_GpioClockEnable`, `GPIO_Init`, `RCC_EnablePeriphClock`, `RCC_SetKernelClock`,
`I2C_MasterInit`, `I2C_Start`, `I2C_StartNoStop`, `I2C_TransferComplete`, `I2C_Restart`,
`I2C_TryWrite`, `I2C_TryRead`, `I2C_StopDetected`, `I2C_ClearStop`, `I2C_GetErrors`,
`I2C_ClearErrors`.
