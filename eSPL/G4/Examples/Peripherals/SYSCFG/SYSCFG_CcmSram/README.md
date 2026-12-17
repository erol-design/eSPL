# SYSCFG_CcmSram

## Description

The CCM SRAM (10 KB on G431, 32 KB on G474, 16 KB on G491; 1 KB pages) at 0x10000000 and its
alias right after SRAM2 (0x20005800 on G431, 0x20018000 on G474 / G491), and the SYSCFG
functions around it:

1. The example computes which CCM pages the image uses (static data up to the linker's data
   end, and the stack with a 2 KB reserve below the initial stack pointer) and touches only free
   pages. With the GNU ld template script (RAM = 32 KB at 0x20000000, `_estack` at its top) the
   G431 stack sits in CCM pages 8 and 9. The Keil project (Arm startup: 1 KB stack inside the ZI
   data, `--rw-base` without a scatter file) keeps stack and data in SRAM1, so all 10 pages are
   free.
2. Two views: CPU writes a page through 0x1000xxxx and reads it through the alias; the DMA
   writes it through the alias (its only access path) and the CPU checks it at 0x1000xxxx.
3. Hardware erase (`SYSCFG_CcmEraseStart`, bounded `SYSCFG_CcmEraseStatus`), only when no CCM
   page is in use (Keil builds, G474 / G491 builds); skipped and reported on a GNU ld G431
   build.
4. Write protection of the free page (write-once until reset), then a DMA write into it; the
   TE flag and the number of changed words are printed as observed (RM0440 does not state the
   bus response). The CPU never writes a protected page.
5. Memory mode at address 0, FPU interrupt enables, analog switch supply (VDDA), parity flag.

The comment block explains how code and data would be placed in the CCM with a linker region.
ES0431 2.2.6 (first SRAM write after reset lost) is a startup duty; the CMSIS startup of the
examples does not do the dummy reads.

## Hardware

NUCLEO-G431RB, no wiring. Console: ST-LINK virtual COM port, 115200 8N1. Press the reset button
to remove the write protection (system reset only).

## Expected result

GNU ld (CMake) build on NUCLEO-G431RB:

```
SYSCFG_CcmSram: CCM SRAM views, erase, write protection
CCM 10 KB at 0x10000000, alias 0x20005800; data end 0x20000248, initial SP 0x20008000; free pages 0x000000FF
page 0: CPU write at 0x10000000, read at 0x20005800: wrong words 0
        DMA write to the alias, read at 0x1000xxxx: flags 0x00000002, wrong words 0  OK
erase skipped: CCM pages 0x00000300 hold this image's data or stack
write protection: SWPR 0x00000001, DMA write into page 0: flags 0x00000008 (TE), words changed 0  page protected
MEM_MODE 0 (flash at 0), FPU_IE 0x7C000000, analog switch supply VDDA, parity error flag 0
done
```

Keil build on NUCLEO-G431RB: `initial SP` lies below `data end` (stack inside the ZI data),
`free pages 0x000003FF`, and the erase line reads
`hardware erase of 10 KB: non-zero words 0  OK` instead of `erase skipped ...`.

The data end depends on the build. The flags and the `(TE)` in the protection line are a guess
that the bench run must confirm: RM0440 does not specify the bus response to a write into a
protected CCM page, the line prints what the silicon does; `words changed 0` is the expected
protection effect. On NUCLEO-G474RE all 32 pages are free and the erase line reads
`hardware erase of 32 KB: non-zero words 0  OK`.

## Driver calls

`RCC_EnablePeriphClock`, `SYSCFG_CcmEraseStart`, `SYSCFG_CcmEraseStatus`,
`SYSCFG_CcmWriteProtect`, `SYSCFG_GetCcmWriteProtect`, `SYSCFG_GetMemoryMode`,
`SYSCFG_GetFpuInterrupts`, `SYSCFG_SetAnalogSwitchSupply`, `SYSCFG_GetParityError`, `DMA_DeInit`,
`DMA_Init`, `DMA_Enable`, `DMA_Flags`.
