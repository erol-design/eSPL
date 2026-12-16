# ST CMSIS Device G4 (third party)

Component: STMicroelectronics `cmsis_device_g4`, version V1.2.6 (`__STM32G4_CMSIS_VERSION` in
`Include/stm32g4xx.h`). Imported with the migrated driver baseline (be1ae0f, 2026-11-14); the
original download (tag, archive hash) was not recorded. Changed in this repository only by the
vector table fixes listed below (2026-12-02); upstream V1.2.6 (06-Feb-2026, GitHub master) has
the same defects.
License: Apache 2.0 (`LICENSE.md`, the upstream cmsis_device_g4 license; the file headers refer
to the LICENSE file).

Layout: `Include/`, `Source/system_stm32g4xx.c`, `Source/startup/{arm,gcc,iar}`.

| File | SHA-256 |
|---|---|
| `Include/stm32g4xx.h` | `6c074c8813dce7f1349f99d5f941b75276d44e3983618d4f3773de060adc80ff` |
| `Include/stm32g431xx.h` | `24e2bc3be8a04bb5f2f46e43f52ea9ceeeb003cd8d7b7f38c0f62905d43f1411` |
| `Include/stm32g474xx.h` | `e7e5851721452c415c627e233d0a617b72ba891718a4f12a495b20dee25d82b0` |
| `Include/system_stm32g4xx.h` | `36304c07e9cee84064015ebd7ae517af6f466c466c1bbf5e342c57a296601db2` |
| `Source/system_stm32g4xx.c` | `1de96c381d922635dabc0836d315d66c99b4e9d4a407fef6ee6f5c4e32b0791a` |

## Local changes

2026-12-02, found by `Tests/run_irq_vector_check.sh` (METHOD/tools/irq_vector_check.sh): every
IRQn_Type member must have `<name>_IRQHandler` in vector slot 16 + n of each startup flavour.
Upstream startups left these slots 0 although the device header defines the IRQ; an enabled
interrupt there makes the core fetch address 0 (HardFault) instead of reaching a handler.
Wiring a handler into a slot is harmless even where the silicon never raises that IRQ, so the
startups follow the header (silicon presence is not claimed, PROJECT_RULES).

| Device | Flavours | Change |
|---|---|---|
| STM32G471xx | arm, gcc, iar | IRQ 21/22 `FDCAN1_IT0/IT1_IRQHandler`, IRQ 77..80 `TIM20_BRK/UP/TRG_COM/CC_IRQHandler`, IRQ 86/87 `FDCAN2_IT0/IT1_IRQHandler` (were Reserved; enum and peripheral defines exist) |
| STM32G411xB, STM32G411xC | arm, gcc, iar | IRQ 65 `COMP4_IRQHandler` (was Reserved; enum `COMP4_IRQn = 65`, alias `COMP4_5_6_IRQHandler`) |
| STM32G4A1xx | arm | IRQ 85 `AES_IRQHandler`; upstream had `DCD AES_IRQn` (wrong name) in slot 82 (wrong slot), gcc and iar were correct |
