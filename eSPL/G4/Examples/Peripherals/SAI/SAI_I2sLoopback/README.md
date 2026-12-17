# SAI_I2sLoopback

## Description

SAI1 block A is an I2S (Philips) master transmitter and block B an I2S slave receiver that runs
synchronously with A inside SAI1 (internal sync: B uses A's bit clock and word select, only the
data line leaves the chip). 32 stereo frames of 16-bit samples are sent on SD_A and received on
SD_B through one jumper; the example checks that every sample arrives in its own channel.
I2S is built from the free protocol: 32-bit frame, FS active low for the left channel, FS one bit
before the MSB, data sampled on the rising SCK edge. Clock: HSI16 kernel clock, MCLK 8 MHz,
SCK 1 MHz, FS 31.25 kHz.

Shows the FIFO preload with SAIEN = 0, the enable order (synchronous slave B before the clock
master A, RM0440 43.4.4), polled streaming with `SAI_TryWrite` / `SAI_TryRead` and a time bound,
the overrun flag on B, and the disable order (master first, slave right after, both polled with
`SAI_IsDisabled`, RM0440 43.4.15). The receiver may start a frame late; a start offset of up to
2 words is accepted, an odd offset (channels swapped) is a failure.

On a SKU without SAI1 (G411) the example only prints
`SAI_I2sLoopback: needs a SKU with SAI1 (NUCLEO-G431RB)`.

## Hardware

NUCLEO-G431RB, one jumper: PC1 (Arduino A4, SAI1_SD_A, AF13) to PB5 (Arduino D4, SAI1_SD_B,
AF12). PB10 (Arduino D6, SCK_A, AF14) and PA9 (Arduino D8, FS_A, AF14) are configured but not
wired: bench finding O-6 (2026-11-18) shows that the bit clock runs only with SCK_A in its
alternate function and that the internally synchronous block B needs FS_A in its alternate
function too. A scope on D6 / D8 shows SCK and word select. Console: ST-LINK virtual COM port,
115200 8N1. Labels checked against UM2505 Rev 7: A4 = PC1 (CN8 pin 5, solder bridge SB35; the
alternative SB34 puts PB9 there), D4 = PB5, D6 = PB10, D8 = PA9. AF numbers checked in DS12589.

## Expected result

```
SAI_I2sLoopback: SAI1 A I2S master TX -> B sync slave RX, wire PC1 (A4) to PB5 (D4)
MCLK 8000000 Hz, SCK 1000000 Hz, FS 31250 Hz
received 72 of 72 words, B flags 0x00000000
data lined up at word offset 0, frame 1: left 0x00000811 right 0x0000F7EE
I2S loop-back OK, 32 stereo frames
```

The offset may also read 2. Without the jumper SD_B reads 0 (pull-down) and the result is
`I2S loop-back FAILED (check the jumper)`. LED: slow blink = OK, fast blink = failed.

## Driver calls

`RCC_GpioClockEnable`, `GPIO_Init`, `RCC_SetKernelClock`, `RCC_EnablePeriphClock`,
`RCC_AssertPeriphReset`, `RCC_ReleasePeriphReset`, `SAI_CalcClocks`, `SAI_BlockInit`,
`SAI_TryWrite`, `SAI_TryRead`, `SAI_Enable`, `SAI_GetFlags`, `SAI_Disable`, `SAI_IsDisabled`.
