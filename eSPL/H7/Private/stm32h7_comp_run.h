#ifndef STM32H7_COMP_RUN_H
#define STM32H7_COMP_RUN_H
/* "COMP is running" for the RCC clock protections (Docs/v0.7_COMP_CONTRACT.md D-6 / D-10, U-16 family, private). RCC only
 * READS the CFGR registers; it never calls the COMP driver and never writes a COMP register. Running: the COMP bus clock
 * is on (the registers cannot be read otherwise) and CFGR1 / CFGR2 has EN = 1 or LOCK = 1 (a locked channel is protected
 * too: whether COMP12RST clears LOCK is not documented). */
#include <stdint.h>
#include "stm32h7xx.h"

static inline uint32_t Comp_Running(void)
{
    if ((RCC->APB4ENR & RCC_APB4ENR_COMP12EN) == 0U)
    {
        return 0U;
    }
    return (((COMP1->CFGR | COMP2->CFGR) & (COMP_CFGRx_EN | COMP_CFGRx_LOCK)) != 0U) ? 1U : 0U;
}

#endif /* STM32H7_COMP_RUN_H */
