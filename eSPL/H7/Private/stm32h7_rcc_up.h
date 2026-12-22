#ifndef STM32H7_RCC_UP_H
#define STM32H7_RCC_UP_H
/* Clock tree rounded up, shared by the RCC, FLASH and PWR drivers (private; not part of the API).
 *
 * RCC_GetClocks rounds every clock down to whole Hz. A limit check ("clock <= limit", RM0433 Table 17 flash wait
 * states, DS12110 clock limits per VOS) on a rounded-down value lets a clock a fraction of 1 Hz above the limit pass.
 * Rcc_GetClocksUp rounds every division up; chained round-up divisions give the round-up of the exact quotient, so
 * "up-rounded clock <= integer limit" holds exactly when the exact clock is within the limit (2026-12-21, M460-015
 * propagation, M460 WORK_QUEUE Q-014). Same answers as RCC_GetClocks except the rounding (hse_hz 0 with HSE in use:
 * STATE; HSIDIVF = 0: BUSY). c must not be NULL (internal callers pass a local). */
#include <stdint.h>
#include "stm32h7_status.h"
#include "stm32h7_rcc.h"

SPL_Status Rcc_GetClocksUp(uint32_t hse_hz, RCC_ClocksTypeDef *c);

#endif /* STM32H7_RCC_UP_H */
