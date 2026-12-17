# eSPL H7 examples

Keil MDK projects (Arm Compiler 6) for the **STM32H735G-DK** board with its microSD slot CN2.

| Example | Function |
|---|---|
| `H735_SdUsbMsc` | The microSD card appears on a PC as a USB disk (TinyUSB mass storage, full speed) |
| `H735_SdBench` | SD card reading, speed and FatFs test; also shows the FatFs disk functions on top of `eSPL/SD` |

More H7 examples: `eSPL/USB/Examples` (USB device, NUCLEO-H753ZI) and `eSPL/LAN/Examples` (lwIP, NUCLEO-H753ZI).

## Read before use

- **The STM32H735 is not a supported device of this library.** The examples are built with the STM32H743 header and use
  only drivers whose peripheral is the same on both devices. Supply and clocks are set with register writes for the
  H735. Do not run the images on another board: a wrong supply setting can lock out the debugger.
- **The board supply must be the factory setting, Direct SMPS.** If the debugger is locked out, set BOOT0 = 1 (SW1) and
  erase the flash.
- **Use a card without important data.**

## H735_SdUsbMsc

Power the board from the ST-LINK connector CN15, then connect CN14 (USB OTG FS) to the PC. The PC can read and write the
card; eject the disk before removing it. Watch the variable `app` in the debugger. VID / PID 0xCAFE / 0x4A4B are test
values; replace them in a product.

## H735_SdBench

There is no console: the results are in the variable `bench`, to be read with the debugger. The project as delivered only
reads the card. These compile-time options write to it:

| Option | Effect |
|---|---|
| `BENCH_WRITE_TESTS=1` | Writes raw blocks near the end of the card and a file |
| `BENCH_CREATE_FILE=1` | Writes the file `hello.txt` |
| `BENCH_MKFS=1` | **Formats the card, all content is lost** |

`BENCH_FS_TESTS` and `BENCH_PULL_TEST` are further test options; treat them as writing to the card and read the comments in
`main.c` first. After a run with a write option, load the read-only image again; otherwise every
reset repeats the write.
