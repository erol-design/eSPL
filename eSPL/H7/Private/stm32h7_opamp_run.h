#ifndef STM32H7_OPAMP_RUN_H
#define STM32H7_OPAMP_RUN_H
/* "OPAMP is running" for the RCC clock protections (Docs/v0.7_OPAMP_CONTRACT.md D-6, U-16 family, private). RCC only READS
 * OPAMPx_CSR; it never calls the OPAMP driver and never writes an OPAMP register. Running: the OPAMP bus clock is on
 * (OPAMPEN = 1: the registers cannot be read otherwise) and OPAMP1.CSR.OPAEN or OPAMP2.CSR.OPAEN = 1 (one clock and one
 * reset serve both amplifiers). */
#include <stdint.h>
#include "stm32h7xx.h"

static inline uint32_t Opamp_Running(void)
{
    if ((RCC->APB1HENR & RCC_APB1HENR_OPAMPEN) == 0U)
    {
        return 0U;
    }
    return (((OPAMP1->CSR | OPAMP2->CSR) & OPAMP_CSR_OPAMPxEN) != 0U) ? 1U : 0U;
}

#endif /* STM32H7_OPAMP_RUN_H */
