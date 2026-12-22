/* SPDX-License-Identifier: MIT */
/* Internal RCC service for the other G0 modules. Not a public API.
 * STM32G0_RccHclkUp: HCLK from the current SYSCLK source and HPRE, rounded UP to a whole Hz (the
 * PLL output in * N / (M * R) and the HPRE division can be fractional). For limit checks
 * "HCLK <= limit": a truncated clock a fraction of 1 Hz above the limit compared as equal to it
 * (M460-015 propagation, M460 Docs/WORK_QUEUE.md Q-014). Errors as RCC_GetClocks (STATE: source
 * not usable, hse_hz 0 for HSE). Compiled at SPL_CHECK_FULL only (used only by checks). */
#ifndef STM32G0_RCC_PRIV_H
#define STM32G0_RCC_PRIV_H

#include <stdint.h>
#include "stm32g0_status.h"

#if SPL_CHECK_LEVEL == SPL_CHECK_FULL
SPL_Status STM32G0_RccHclkUp(uint32_t hse_hz, uint32_t *hclk_hz);
#endif

#endif /* STM32G0_RCC_PRIV_H */
