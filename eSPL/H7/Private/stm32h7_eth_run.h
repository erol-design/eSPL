#ifndef STM32H7_ETH_RUN_H
#define STM32H7_ETH_RUN_H
/* "ETH is running" for the RCC clock protections (Docs/v0.12_ETH_CONTRACT.md D-8, RCC-57, U-16 family, private). RCC only READS
 * the ETH registers; it never calls the ETH driver and never writes an ETH register. Running: the ETH MAC bus clock is on (the
 * registers cannot be read otherwise) and the MAC transmitter / receiver or a DMA engine is started (MACCR.TE / RE,
 * DMACTCR.ST, DMACRCR.SR). Stopping the clock or resetting the MAC under a running DMA hangs the AHB master or sends a
 * broken frame: ETH_Stop (or ETH_Abort) first. */
#include <stdint.h>
#include "stm32h7xx.h"

static inline uint32_t Eth_Running(void)
{
    if ((RCC->AHB1ENR & RCC_AHB1ENR_ETH1MACEN) == 0U)
    {
        return 0U;
    }
    if ((ETH->MACCR & (ETH_MACCR_TE | ETH_MACCR_RE)) != 0U)
    {
        return 1U;
    }
    return (((ETH->DMACTCR & ETH_DMACTCR_ST) != 0U) || ((ETH->DMACRCR & ETH_DMACRCR_SR) != 0U)) ? 1U : 0U;
}

#endif /* STM32H7_ETH_RUN_H */
