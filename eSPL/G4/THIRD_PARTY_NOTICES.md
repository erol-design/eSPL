# Third-party notices - eSPL STM32G4

The eSPL STM32G4 driver code (`Inc/`, `Src/`, `Private/`, `Tests/`, `Tools/`, `Examples/`, `Docs/`)
is licensed under the MIT License (`LICENSE`). The folders below are third-party code, shipped
under their own licenses; the MIT License does not apply to them. They are unmodified except for
the startup vector table fixes listed in `CMSIS/Device/SOURCE.md`.

| Folder | Component | Copyright | License | License text |
|---|---|---|---|---|
| `CMSIS/Core` | CMSIS Core(M) 5.6 (CMSIS_5 pdsc 5.9.0) | Arm Limited | Apache-2.0 | `CMSIS/Core/LICENSE.md`, SPDX line in every file |
| `CMSIS/Device` | ST cmsis_device_g4 V1.2.6 (device headers, system file, startup files) | STMicroelectronics | Apache-2.0 | `CMSIS/Device/LICENSE.md` |

Origin of each component: `CMSIS/Core/SOURCE.md`, `CMSIS/Device/SOURCE.md`.

The shared headers in `../Common/Inc` are eSPL code under the MIT License (repository `LICENSE`).
