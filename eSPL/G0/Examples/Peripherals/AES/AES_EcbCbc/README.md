# AES_EcbCbc

## Description

AES-128 ECB and CBC encryption and decryption of the NIST SP 800-38A test vectors (F.1 and F.2,
four blocks each); every output block is compared with the published value. Shows the word order
of key / IV registers (AES_KEYR0 = last key word), ECB decryption with Mode 2 (key derivation) +
Mode 3, and CBC decryption with Mode 4.

## Hardware

Needs a device with AES: STM32G041 / G061 / G081 / G0C1. **NUCLEO-G0B1RE has no AES** (the
example builds there and prints that it needs another SKU); this example is build-verified for
STM32G0C1. Run it on a board with one of these devices (for example STM32G081B-EVAL): build with
`-DESPL_G0_DEVICE=STM32G081xx` and a matching `-DEX_LINKER_SCRIPT`, and adapt the LED, button and
console macros in `Examples/Basic/ex_board.h`. No wiring. Console 115200 8N1.

## Expected result

```
AES_EcbCbc: NIST SP 800-38A AES-128 ECB / CBC
ECB encrypt last word 0x04725DD4  OK
ECB decrypt last word 0xE66C3710  OK
CBC encrypt last word 0x7586E1A7  OK
CBC decrypt last word 0xE66C3710  OK
```

LED: slow blink = all OK, fast blink = a check failed.

## Driver calls

`RCC_EnablePeriphClock`, `AES_Disable`, `AES_Config`, `AES_SetKey`, `AES_SetIv`, `AES_Enable`,
`AES_TryComplete`, `AES_GetEnabled`, `AES_WriteBlock`, `AES_TryReadBlock`.
