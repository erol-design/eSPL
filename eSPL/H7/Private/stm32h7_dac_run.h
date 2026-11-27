#ifndef STM32H7_DAC_RUN_H
#define STM32H7_DAC_RUN_H
/* "DAC is running" for the RCC clock protections (Docs/v0.7_DAC_CONTRACT.md D-8, U-16 family, private). RCC only
 * READS DAC_CR; it never calls the DAC driver and never writes a DAC register. Running: the DAC bus clock is on
 * (the registers cannot be read otherwise) and CR.EN1 or CR.EN2 = 1. */
#include <stdint.h>
#include "stm32h7xx.h"

static inline uint32_t Dac_Running(void)
{
    if ((RCC->APB1LENR & RCC_APB1LENR_DAC12EN) == 0U)
    {
        return 0U;
    }
    return ((DAC1->CR & (DAC_CR_EN1 | DAC_CR_EN2)) != 0U) ? 1U : 0U;
}

#endif /* STM32H7_DAC_RUN_H */
