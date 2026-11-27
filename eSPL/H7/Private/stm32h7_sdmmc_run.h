#ifndef STM32H7_SDMMC_RUN_H
#define STM32H7_SDMMC_RUN_H
/* SDMMC state read by the RCC clock protections (Docs/v0.10_SDMMC_CONTRACT.md RCC-67, RCC-68; U-16
 * family, private). RCC only READS the SDMMC registers; it never calls the SDMMC driver and never
 * writes an SDMMC register. Running: the bus clock of the instance is on (the registers cannot be
 * read otherwise) and the CPSM or the DPSM is active (STAR.CPSMACT / DPSMACT) or the IDMA is
 * enabled (IDMACTRLR.IDMAEN: a prepared transfer). PWRCTRL = ON alone is not running: only the RCC
 * reset leaves it. */
#include <stdint.h>
#include "stm32h7xx.h"

static inline uint32_t Sdmmc_InstanceRunning(const SDMMC_TypeDef *s)
{
    return (((s->STA & (SDMMC_STA_CPSMACT | SDMMC_STA_DPSMACT)) != 0U) ||
            ((s->IDMACTRL & SDMMC_IDMA_IDMAEN) != 0U))
               ? 1U
               : 0U;
}

static inline uint32_t Sdmmc1_Running(void)
{
    return ((RCC->AHB3ENR & RCC_AHB3ENR_SDMMC1EN) != 0U) ? Sdmmc_InstanceRunning(SDMMC1) : 0U;
}

static inline uint32_t Sdmmc2_Running(void)
{
    return ((RCC->AHB2ENR & RCC_AHB2ENR_SDMMC2EN) != 0U) ? Sdmmc_InstanceRunning(SDMMC2) : 0U;
}

#endif /* STM32H7_SDMMC_RUN_H */
