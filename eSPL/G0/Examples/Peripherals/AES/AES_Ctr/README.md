# AES_Ctr

## Description

AES-128 counter mode with the NIST SP 800-38A F.5.1 / F.5.2 test vectors: encrypts four blocks,
reads back the 32-bit counter (it advanced by four), decrypts and compares. CTR needs no key
derivation; the counter block sits in the IV registers with AES_IVR0 = its last 32 bits.

## Hardware

Needs a device with AES: STM32G041 / G061 / G081 / G0C1. **NUCLEO-G0B1RE has no AES** (the
example builds there and prints that it needs another SKU); build-verified for STM32G0C1. Run it on
such a board (for example STM32G081B-EVAL) with the device / linker script options and the
`Examples/Basic/ex_board.h` pin macros adapted. No wiring. Console 115200 8N1.

## Expected result

```
AES_Ctr: NIST SP 800-38A CTR-AES128
CTR encrypt  OK
counter after 4 blocks 0xFCFDFF03  OK
CTR decrypt  OK
```

LED: slow blink = all OK, fast blink = a check failed.

## Driver calls

`RCC_EnablePeriphClock`, `AES_Disable`, `AES_Config`, `AES_SetKey`, `AES_SetIv`, `AES_Enable`,
`AES_WriteBlock`, `AES_TryReadBlock`, `AES_GetIv`.
