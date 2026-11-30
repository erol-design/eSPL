#ifndef STM32H7_SPI_RUN_H
#define STM32H7_SPI_RUN_H
/* SPI state read by the RCC SPI kernel clock selector (Docs/v0.4_SPI_CONTRACT.md "RCC", RCC-70; AIDP Campaign 2 IMP-014;
 * private). RCC only READS the SPI registers; it never calls the SPI driver and never writes an SPI register. Running: the
 * bus clock of the instance is on (an SPI register cannot be read otherwise) and SPI_CR1.SPE = 1 (SPI or I2S mode: the
 * kernel clock drives the shift register, the master SCK or the I2S clock generator).
 * Selector groups (RM0433 8.7.20 / 8.7.22): 0 = SPI1, SPI2, SPI3 (D2CCIP1R.SPI123SEL); 1 = SPI4, SPI5 (D2CCIP1R.SPI45SEL);
 * 2 = SPI6 (D3CCIPR.SPI6SEL). */
#include <stdint.h>
#include "stm32h7xx.h"

static inline uint32_t Spi_InstanceRunning(volatile uint32_t *enr, uint32_t en_bit, const SPI_TypeDef *spi)
{
    if ((*enr & en_bit) == 0U)
    {
        return 0U;
    }
    return ((spi->CR1 & SPI_CR1_SPE) != 0U) ? 1U : 0U;
}

static inline uint32_t Spi_GroupRunning(uint32_t grp)
{
    uint32_t r = 0U;

    if (grp == 0U)
    {
        r = Spi_InstanceRunning(&RCC->APB2ENR, RCC_APB2ENR_SPI1EN, SPI1) |
            Spi_InstanceRunning(&RCC->APB1LENR, RCC_APB1LENR_SPI2EN, SPI2) |
            Spi_InstanceRunning(&RCC->APB1LENR, RCC_APB1LENR_SPI3EN, SPI3);
    }
    else if (grp == 1U)
    {
        r = Spi_InstanceRunning(&RCC->APB2ENR, RCC_APB2ENR_SPI4EN, SPI4) |
            Spi_InstanceRunning(&RCC->APB2ENR, RCC_APB2ENR_SPI5EN, SPI5);
    }
    else
    {
        r = Spi_InstanceRunning(&RCC->APB4ENR, RCC_APB4ENR_SPI6EN, SPI6);
    }
    return r;
}

#endif /* STM32H7_SPI_RUN_H */
