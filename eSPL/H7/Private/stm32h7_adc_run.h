#ifndef STM32H7_ADC_RUN_H
#define STM32H7_ADC_RUN_H
/* "ADC is running" for the RCC clock protections (Docs/v0.7_ADC_CONTRACT.md D-7, U-16 family, private). RCC only
 * READS ADC_CR; it never calls the ADC driver and never writes an ADC register. Running: the ADC bus clock is on
 * (the registers cannot be read otherwise) and CR.ADEN = 1 (ADEN is cleared by hardware after ADDIS). */
#include <stdint.h>
#include "stm32h7xx.h"

static inline uint32_t Adc12_Running(void)
{
    if ((RCC->AHB1ENR & RCC_AHB1ENR_ADC12EN) == 0U)
    {
        return 0U;
    }
    return (((ADC1->CR & ADC_CR_ADEN) != 0U) || ((ADC2->CR & ADC_CR_ADEN) != 0U)) ? 1U : 0U;
}

static inline uint32_t Adc3_Running(void)
{
    if ((RCC->AHB4ENR & RCC_AHB4ENR_ADC3EN) == 0U)
    {
        return 0U;
    }
    return ((ADC3->CR & ADC_CR_ADEN) != 0U) ? 1U : 0U;
}

static inline uint32_t Adc_Running(void)
{
    return ((Adc12_Running() != 0U) || (Adc3_Running() != 0U)) ? 1U : 0U;
}

#endif /* STM32H7_ADC_RUN_H */
