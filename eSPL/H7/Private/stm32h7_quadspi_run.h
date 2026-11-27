#ifndef STM32H7_QUADSPI_RUN_H
#define STM32H7_QUADSPI_RUN_H
/* QUADSPI state read by the RCC clock protections and by the QUADSPI driver (Docs/v0.8_QUADSPI_DLYB_CONTRACT.md RCC-58, RCC-59,
 * errata 2.7.6; U-16 family, private). RCC only READS the QUADSPI registers; it never calls the QUADSPI driver and never writes
 * a QUADSPI register. Running: the QUADSPI bus clock is on (QSPIEN = 1: the registers cannot be read otherwise) and CR.EN = 1
 * (indirect transfer, auto-polling or memory-mapped mode, code may run from the bank) or SR.BUSY = 1. */
#include <stdint.h>
#include "stm32h7xx.h"

static inline uint32_t Quadspi_Running(void)
{
    if ((RCC->AHB3ENR & RCC_AHB3ENR_QSPIEN) == 0U)
    {
        return 0U;
    }
    /* BUSY = 1 with EN = 0 is the end of the errata 2.7.4 sequence of QSPI_Init (the disable is still completing): also running */
    return (((QUADSPI->CR & QUADSPI_CR_EN) != 0U) || ((QUADSPI->SR & QUADSPI_SR_BUSY) != 0U)) ? 1U : 0U;
}

/* 1 when the QUADSPI bus clock is on and CR.PRESCALER is even (division factor PRESCALER + 1 odd: duty cycle not 50%, RM 23.5.1;
 * RCC-59: hclk3 as kernel clock would break errata 2.7.6). */
static inline uint32_t Quadspi_PrescalerEven(void)
{
    if ((RCC->AHB3ENR & RCC_AHB3ENR_QSPIEN) == 0U)
    {
        return 0U;
    }
    return (((QUADSPI->CR >> QUADSPI_CR_PRESCALER_Pos) & 1U) == 0U) ? 1U : 0U;
}

/* 1 when the QUADSPI kernel clock is rcc_hclk3 (QSPISEL = 00) and the division factor is odd (prescaler even, errata 2.7.6,
 * QSPI_Init). Pure RCC read. */
static inline uint32_t Quadspi_HclkOddDivide(uint32_t prescaler)
{
    return (((RCC->D1CCIPR & RCC_D1CCIPR_QSPISEL_Msk) == 0U) && ((prescaler & 1U) == 0U)) ? 1U : 0U;
}

#endif /* STM32H7_QUADSPI_RUN_H */
