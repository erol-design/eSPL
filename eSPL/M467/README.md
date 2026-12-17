# eSPL M467

Driver package for the Nuvoton M467 (M460 series, Cortex-M4F). Unlike the STM32 families, it is
not a new driver set: it is the Nuvoton M460 BSP with reviewed fixes, plus eSPL drivers for
Ethernet and the SD card. The Nuvoton API names (`CLK_SetCoreClock`, `UART_Open`) are kept.

Version: development snapshot, pre-release. See [RELEASE_NOTES.md](RELEASE_NOTES.md).

## Content

| Path | Content |
|---|---|
| `BSP/Library` | Patched Nuvoton BSP: `StdDriver`, device headers, startup, CMSIS Core headers |
| `EMAC` | `m460_eth`: Ethernet MAC + DMA driver (RMII), returns `SPL_Status` |
| `SDH` | `m460_sd`: SD card wrapper over the BSP SDH driver; `m460_sd_diskio.c`: FatFs disk I/O |
| `Examples/M467_Template` | Start project for NuMaker-M467HJ (Keil MDK) |

## Differences from the vendor BSP

Changed places are marked `eSPL patch NNNN` in the source. Some functions now report an error or
refuse an argument where the vendor code continued silently, so check the return values and read
the function comment before replacing the vendor BSP in an existing project. Example:
`CLK_SetCoreClock` returns 0 when HXT is not stable instead of falling back to the HIRC.

The BSP header `emac_reg.h` does not match the Ethernet MAC of this device; use `m460_eth.h`.

## Adding it to a project

1. Add the `BSP/Library/StdDriver/src/*.c` files you need, `system_m460.c` and the startup file
   from `BSP/Library/Device/Nuvoton/m460/Source/{ARM,GCC,IAR}`.
2. Include paths: `BSP/Library/CMSIS/Include`, `BSP/Library/Device/Nuvoton/m460/Include`,
   `BSP/Library/StdDriver/inc`.
3. For `EMAC` or `SDH` also add its `Inc` folder and `eSPL/Common/Inc`.
4. `m460_sd_diskio.c` needs FatFs (`resources/ThirdParty/fatfs/0.16-espl`) with a sector size of 512.

With GCC supply your own syscalls; the vendor file is not included (`THIRD_PARTY_NOTICES.md`).

## Toolchains

Keil MDK with Arm Compiler 6.22 (primary), clang (Arm target, compile check). Other compilers are
not tested.

## Notes

- Nuvoton had published no errata sheet for the M460 series when this package was prepared.
- The crypto, TRNG and key store drivers are included as part of the BSP but were not reviewed.
  Known vendor defect, not fixed: `rng.c` and `trng.c` use an uninitialised time-out counter.
- Some source comments refer to internal design documents that are not published.

## License

MIT (`LICENSE`) for the eSPL code; the Nuvoton BSP and Arm CMSIS files keep their own licenses
(`THIRD_PARTY_NOTICES.md`).
