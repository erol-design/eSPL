#ifndef STM32H7_VREFBUF_RUN_H
#define STM32H7_VREFBUF_RUN_H
/* "VREFBUF is running" for the RCC clock protections (Docs/v0.7_VREFBUF_CONTRACT.md D-5, U-16 family, private). RCC only
 * READS VREFBUF_CSR; it never calls the VREFBUF driver and never writes a VREFBUF register. Running: the VREFBUF bus clock
 * is on (VREFEN = 1: the register cannot be read otherwise) and CSR.ENVR = 1 (buffer or hold mode). */
#include <stdint.h>
#include "stm32h7xx.h"

static inline uint32_t Vrefbuf_Running(void)
{
    if ((RCC->APB4ENR & RCC_APB4ENR_VREFEN) == 0U)
    {
        return 0U;
    }
    return ((VREFBUF->CSR & VREFBUF_CSR_ENVR) != 0U) ? 1U : 0U;
}

#endif /* STM32H7_VREFBUF_RUN_H */
