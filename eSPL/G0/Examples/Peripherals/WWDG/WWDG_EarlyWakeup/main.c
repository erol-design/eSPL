/* SPDX-License-Identifier: MIT */
/* WWDG_EarlyWakeup: window watchdog with the early wakeup interrupt (EWI). The main loop reads
 * the down counter and refreshes it inside the window; press B1 and the refreshes stop: the
 * counter reaches 0x40, the EWI handler prints a last message (one WWDG tick before the reset),
 * then the WWDG resets the MCU. The reset cause is printed at start-up.
 *   PCLK 16 MHz, WDGTB = 7: one counter tick = 4096 x 128 / 16 MHz = 32.8 ms.
 *   Counter 0x7F: reset when T6 clears (0x7F -> 0x3F, 64 ticks = 2.1 s).
 *   Window 0x5F: a refresh is accepted only while the counter is at or below 0x5F (after 32 ticks);
 *   the loop refreshes at 0x4F, well inside the window and 15 ticks before the EWI.
 * Shows: WWDG bus clock (RCC_PERIPH_WWDG); timebase chosen from the real PCLK (RCC_GetClocks,
 * WWDG_CalcTimeoutUs); WWDG_Config (window, EWI) before the irreversible WWDG_Enable; NVIC
 * WWDG_IRQn with a handler that clears EWIF; WWDG_Refresh refuses (SPL_ERR_STATE) a refresh above
 * the window, so the loop checks the counter first. The EWI cannot stop the reset: it only gives
 * time for a last action (here a console message; in a product: save state, safe outputs). */
#include "ex_board.h"

#define WWDG_TIMEBASE 7U
#define WWDG_COUNTER 0x7FU
#define WWDG_WINDOW 0x5FU
#define WWDG_REFRESH_AT 0x4FU

void WWDG_IRQHandler(void);

void WWDG_IRQHandler(void)
{
    EX_CHECK(WWDG_ClearEarlyWakeupFlag());
    Ex_Print("EWI: counter at 0x40, reset in one tick (~33 ms)\r\n");
}

static void PrintResetCause(void)
{
    uint32_t flags = 0U;

    EX_CHECK(RCC_GetResetFlags(&flags));
    Ex_Print("reset cause:");
    if ((flags & RCC_CSR_WWDGRSTF) != 0U)
    {
        Ex_Print(" WWDG");
    }
    if ((flags & RCC_CSR_IWDGRSTF) != 0U)
    {
        Ex_Print(" IWDG");
    }
    if ((flags & RCC_CSR_PINRSTF) != 0U)
    {
        Ex_Print(" PIN");
    }
    if ((flags & RCC_CSR_PWRRSTF) != 0U)
    {
        Ex_Print(" POWER");
    }
    if ((flags & RCC_CSR_SFTRSTF) != 0U)
    {
        Ex_Print(" SOFTWARE");
    }
    Ex_Print("\r\n");
    EX_CHECK(RCC_ClearResetFlags());
}

int main(void)
{
    RCC_ClocksTypeDef clocks;
    uint32_t timeout_us = 0U;
    uint32_t closed_us = 0U;
    uint32_t refreshes = 0U;
    uint8_t stopped = 0U;

    Ex_Init();
    Ex_Print("\r\nWWDG_EarlyWakeup: refresh inside the window; press B1 to stop refreshing\r\n");
    PrintResetCause();

    EX_CHECK(RCC_GetClocks(0U, &clocks));
    EX_CHECK(WWDG_CalcTimeoutUs(clocks.pclk_hz, WWDG_TIMEBASE, WWDG_COUNTER, &timeout_us));
    EX_CHECK(WWDG_CalcTimeoutUs(clocks.pclk_hz, WWDG_TIMEBASE, WWDG_WINDOW, &closed_us));
    Ex_Print("timeout ");
    Ex_PrintU32(timeout_us / 1000U);
    Ex_Print(" ms, window opens after ");
    Ex_PrintU32((timeout_us - closed_us) / 1000U);
    Ex_Print(" ms\r\n");

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_WWDG));
    EX_CHECK(WWDG_Config(WWDG_TIMEBASE, WWDG_WINDOW, 1U));
    EX_CHECK(WWDG_ClearEarlyWakeupFlag());
    EX_CHECK(NVIC_SetIrqPriority(WWDG_IRQn, 0U));
    EX_CHECK(NVIC_ClearPending(WWDG_IRQn)); /* NVIC_Enable caller duty */
    EX_CHECK(NVIC_Enable(WWDG_IRQn));
    EX_CHECK(WWDG_Enable(WWDG_COUNTER)); /* irreversible until the next reset */

    for (;;)
    {
        uint32_t counter = 0U;

        if ((stopped == 0U) && (Ex_ButtonPressed() != 0U))
        {
            stopped = 1U;
            Ex_Print("B1: refresh stopped\r\n");
            Ex_Led(1U);
        }
        EX_CHECK(WWDG_GetCounter(&counter));
        if ((stopped == 0U) && (counter <= WWDG_REFRESH_AT))
        {
            EX_CHECK(WWDG_Refresh(WWDG_COUNTER)); /* counter below the window: accepted */
            refreshes++;
            Ex_LedToggle();
            Ex_Print("refresh ");
            Ex_PrintU32(refreshes);
            Ex_Print(" at counter ");
            Ex_PrintHex(counter);
            Ex_Print("\r\n");
        }
    }
}
