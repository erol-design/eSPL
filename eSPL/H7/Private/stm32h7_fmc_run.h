#ifndef STM32H7_FMC_RUN_H
#define STM32H7_FMC_RUN_H
/* FMC state read by the RCC clock protections (Docs/v0.9_FMC_CONTRACT.md RCC-64, RCC-65; U-16 family, private). RCC only READS the
 * FMC registers; it never calls the FMC driver and never writes an FMC register. Running: the FMC bus clock is on (FMCEN = 1 in
 * RCC_AHB3ENR: the registers cannot be read otherwise) and FMC_BCR1.FMCEN = 1 (the memory controllers are enabled: code or data
 * may be read from a window, the SDRAM refresh runs). */
#include <stdint.h>
#include "stm32h7xx.h"

static inline uint32_t Fmc_Running(void)
{
    if ((RCC->AHB3ENR & RCC_AHB3ENR_FMCEN) == 0U)
    {
        return 0U;
    }
    return ((FMC_Bank1_R->BTCR[0] & FMC_BCR1_FMCEN) != 0U) ? 1U : 0U;
}

#endif /* STM32H7_FMC_RUN_H */
