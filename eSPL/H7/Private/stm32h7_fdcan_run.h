#ifndef STM32H7_FDCAN_RUN_H
#define STM32H7_FDCAN_RUN_H
/* "FDCAN is running" for the RCC clock protections and FDCAN_CcuInit (Docs/v0.6_FDCAN_CONTRACT.md, U-16
 * family, private). RCC only READS CCCR; it never calls the FDCAN driver and never writes an FDCAN
 * register. Running: the FDCAN bus clock is on (FDCANEN = 1: the registers cannot be read otherwise) and
 * CCCR.INIT = 0 on an instance (the hardware sets INIT on bus-off, so this is a hardware-changed bit). */
#include <stdint.h>
#include "stm32h7xx.h"

static inline uint32_t Fdcan_Running(void)
{
    if ((RCC->APB1HENR & RCC_APB1HENR_FDCANEN) == 0U)
    {
        return 0U;
    }
    return (((FDCAN1->CCCR & FDCAN_CCCR_INIT) == 0U) || ((FDCAN2->CCCR & FDCAN_CCCR_INIT) == 0U)) ? 1U
                                                                                                   : 0U;
}

#endif /* STM32H7_FDCAN_RUN_H */
