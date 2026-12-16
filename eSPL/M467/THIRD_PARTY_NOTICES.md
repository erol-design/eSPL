# Third-party notices - eSPL M467

The eSPL code in `EMAC/`, `SDH/` and `Examples/M467_Template/main.c` is licensed under the MIT
License (`LICENSE`). The files below are third-party code under their own licenses; the MIT License
does not apply to them.

| Files | Component | Copyright | License |
|---|---|---|---|
| `BSP/Library/StdDriver`, `BSP/Library/Device` | Nuvoton M460 Series CMSIS BSP `v3.00.005-28-gb4c00335`, **modified** | Nuvoton Technology Corp. | Apache-2.0 (`BSP/LICENSE-Apache-2.0.md`) |
| `BSP/Library/CMSIS/Include` | CMSIS Core(M) headers shipped with the BSP, unmodified | Arm Limited | Apache-2.0; `core_cmFunc.h`, `core_cmInstr.h`, `core_cmSimd.h` and `cmsis_armcc_V6.h` carry a BSD-style license in the file header |
| `Examples/M467_Template/Keil/sram.ini` | Nuvoton BSP project template | Nuvoton Technology Corp. | Apache-2.0 |

## Changes to the Nuvoton BSP

Fixes by Autometry are marked `eSPL patch NNNN` in the changed source files.

Left out of this package: `Source/GCC/_syscalls.c` (its header states that parts come from newlib
sources issued under the GPL), `Source/GCC/semihosting.h` and `Source/CMakeLists.txt`, which
refers to the former. The BSP sample code, documents and USB host, crypto accelerator and
smartcard libraries are not included either.
