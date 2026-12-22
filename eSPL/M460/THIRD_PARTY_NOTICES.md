# Third-party notices - eSPL M460

The eSPL M460 driver code (`Inc/`, `Src/`, `Private/`) is licensed under the MIT License
(`LICENSE`). The files below are third-party code, shipped under their own licenses; the MIT
License does not apply to them.

| File / folder | Component | Copyright | License | License text |
|---|---|---|---|---|
| `Device/m460_device.h` | derived from the Nuvoton `m460.h` (m460bsp 3.00.005-28-gb4c00335): the StdDriver include block is removed, the rest is unchanged | Nuvoton Technology Corp. | Apache-2.0 | SPDX line in the file |
| `CMSIS/Core` | CMSIS Core(M) from the Nuvoton M460 BSP | Arm Limited | Apache-2.0 | `CMSIS/Core/LICENSE.md`, SPDX line in every file |
| `CMSIS/Device` | Nuvoton M460 register headers, Arm startup file | Nuvoton Technology Corp. | Apache-2.0 | `CMSIS/Device/LICENSE.md`, SPDX line in every file |

Origin: `CMSIS/Core/SOURCE.md`, `CMSIS/Device/SOURCE.md`.

The shared headers in `../Common/Inc` are eSPL code under the MIT License (repository `LICENSE`).
