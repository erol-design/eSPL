# FMC_ExternalSram

## Description

Sets up FMC NOR/SRAM sub-bank 1 (NE1, window 0x6000 0000) for an asynchronous 16-bit SRAM,
512K x 16 (for example IS61WV51216, CY62157 or AS6C8016). It uses mode 1 (ACCMOD A) timing at
HCLK = 170 MHz with ADDSET 2, DATAST 10 and BUSTURN 3. That gives a 70.6 ns read cycle, a
58.8 ns NWE pulse (NWE low = DATAST, RM0440 Figure 55) and 17.6 ns bus turnaround (covers the
18..20 ns output-disable time of 55 ns parts), which suits 55 ns and 10 ns parts alike.

The example then checks the memory:

1. Data bus: walking ones.
2. Address bus: a unique value at each power-of-two offset A0..A18.
3. A 4 KB pattern block.
4. Byte lanes: 8-bit writes through NBL0 and NBL1.
5. A 32-bit access, which the FMC splits into two halfword accesses.

Mismatches are counted and the first eight are printed. The example never hangs on a bad
memory.

What the example shows:

- The FMC bus clock and all pins are set up before the first access.
- `FMC_NORSRAM_Disable` comes first: BCR1 resets with MBKEN = 1, and `FMC_NORSRAM_Init` refuses
  an enabled sub-bank.
- `write_timing` is NULL because extended mode is off.
- `FMC_GetBankAddress` gives the window address instead of a hard-coded value.
- Other addresses are written or read between each write and its compare. A floating data bus
  often reads back the last written value, so this catches a missing chip.

On a SKU without FMC (G431, G441, G491, G411) the example only prints
`FMC_ExternalSram: needs a SKU with FMC (STM32G474 in LQFP100/128)`.

## Hardware

The example needs a G473, G474, G483 or G484 in an LQFP100 or LQFP128 package with the full
FMC bus, plus the SRAM, on a custom or evaluation board. It builds for the NUCLEO-G474RE, but
that board's LQFP64 package lacks most FMC pins, so it cannot run there. All pins are AF12:

| Signal | Pins |
|---|---|
| D0..D3 | PD14, PD15, PD0, PD1 |
| D4..D12 | PE7..PE15 |
| D13..D15 | PD8, PD9, PD10 |
| A0, A1 | PF10, PF7 |
| A2..A5 | PF2..PF5 |
| A6..A9 | PF12..PF15 |
| A10..A15 | PG0..PG5 |
| A16..A18 | PD11..PD13 |
| NOE / NWE / NE1 | PD4 (/OE), PD5 (/WE), PD7 (/CE) |
| NBL0 / NBL1 | PE0 (/LB), PE1 (/UB) |

In 16-bit mode, FMC A[18:0] carries HADDR[19:1]: SRAM word n sits at byte offset 2 x n.

Console: LPUART1 on PA2/PA3 (the ST-LINK virtual COM port on a Nucleo), 115200 8N1.

The board helpers assume NUCLEO hardware: `Ex_SystemClock170MHz` needs a 24 MHz HSE crystal
(`EX_HSE_HZ`, it stops with a timeout otherwise), LED on PA5, button on PC13. On another board
adapt the `EX_*` macros in `Common/ex_board.h`; the FMC timing above assumes HCLK = 170 MHz.
Not verified on hardware (no board with the full FMC bus at hand).

## Expected result

```
FMC_ExternalSram: 16-bit async SRAM on FMC NE1, mode A, ADDSET 2 DATAST 10 at 170 MHz
window 0x60000000, size 0x00100000
errors: 0
external SRAM OK
```

With a missing chip or a wiring fault, the first mismatches are printed and the result is
`external SRAM FAILED (check wiring, timing, VCC)`. An example mismatch line:

```
address bus: offset 0x00000400 wrote 0x0000AA0A read 0x0000AA0B
```

The LED blinks slowly when the memory is OK and fast when it failed.

## Driver calls

`Ex_SystemClock170MHz`, `RCC_GpioClockEnable`, `GPIO_Init`, `RCC_EnablePeriphClock`,
`FMC_NORSRAM_Disable`, `FMC_NORSRAM_Init`, `FMC_NORSRAM_Enable`, `FMC_GetBankAddress`.
