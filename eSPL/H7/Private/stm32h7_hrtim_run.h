#ifndef STM32H7_HRTIM_RUN_H
#define STM32H7_HRTIM_RUN_H
/* "HRTIM is running" for the RCC and PWR clock protections (Docs/v0.5_HRTIM_CONTRACT.md Karar U-3,
 * private). RCC and PWR only READ the HRTIM register map and RCC_APB2ENR; they never call the
 * HRTIM driver and never write an HRTIM register. With HRTIMEN = 0 the HRTIM registers cannot be
 * read and the HRTIM counts as not running. Running: some MCR.TxCEN is set (software bit) or some
 * OENR bit is set (hardware clears it on a fault). */
#include <stdint.h>
#include "stm32h7xx.h"

#define HRTIM_RUN_MCR_TCEN_ALL 0x003E0000U /* TACEN..TECEN */
#define HRTIM_RUN_OENR_ALL 0x000003FFU

static inline uint32_t Hrtim_Running(void)
{
    if ((RCC->APB2ENR & RCC_APB2ENR_HRTIMEN) == 0U)
    {
        return 0U;
    }
    return (((HRTIM1->sMasterRegs.MCR & HRTIM_RUN_MCR_TCEN_ALL) != 0U) ||
            ((HRTIM1->sCommonRegs.OENR & HRTIM_RUN_OENR_ALL) != 0U))
               ? 1U
               : 0U;
}

#endif /* STM32H7_HRTIM_RUN_H */
