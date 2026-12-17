/* SPDX-License-Identifier: MIT */
/* WWDG_EarlyWakeup: window watchdog with the early wakeup interrupt (EWI). The main loop reads
 * the down counter and refreshes it inside the window; press B1 and the refreshes stop: the
 * counter reaches 0x40, the EWI handler prints a last message (one WWDG tick before the reset),
 * then the WWDG resets the MCU. The reset cause is printed at start-up.
 *   PCLK1 16 MHz (after reset), WDGTB = 7: one counter tick = 4096 x 128 / 16 MHz = 32.8 ms.
 *   Counter 0x7F: reset when T6 clears (0x7F -> 0x3F, 64 ticks = 2.1 s).
 *   Window 0x5F: a refresh is accepted only while the counter is at or below 0x5F (after 32
 *   ticks = 1.05 s); the loop refreshes at 0x4F, well inside the window and 15 ticks before the
 *   EWI.
 * Shows:
 *   - WWDG bus clock first (RCC_PERIPH_WWDG); timebase chosen from the real PCLK1 (RCC_GetClocks,
 *     WWDG_CalcTimeoutUs).
 *   - WWDG_Config (window, EWI) before the irreversible WWDG_Enable.
 *   - G4 order for the EWI: EWIF is cleared AFTER WWDG_Enable, then NVIC pending cleared and the
 *     WWDG_IRQn enabled. The counter runs free also while WDGA = 0 and sets EWIF whenever it
 *     passes 0x40, so a clear before the enable can be undone before it (NUCLEO-G431RB, G6 T34).
 *   - WWDG_Refresh refuses (SPL_ERR_STATE) a refresh above the window instead of resetting the
 *     MCU, so the loop checks the counter first; the refresh is done in the main loop only, never
 *     in the EWI handler (CCL-2 WDG-02a/02b).
 *   - The EWI cannot stop the reset: it only gives one tick (32.8 ms) for a last action (here a
 *     console message, about 5 ms; in a product: save state, safe outputs). The handler clears
 *     EWIF so that the interrupt does not re-enter at once.
 *   - Reset flags read and acted on (printed) BEFORE RCC_ClearResetFlags (CCL-2 WDG-06).
 * Debugger: the WWDG keeps counting while the core is halted (DBGMCU DBG_WWDG_STOP = 0). */
#include "ex_board.h"

#define WWDG_TIMEBASE 7U
#define WWDG_COUNTER 0x7FU
#define WWDG_WINDOW 0x5FU
#define WWDG_REFRESH_AT 0x4FU

void WWDG_IRQHandler(void);

void WWDG_IRQHandler(void)
{
    EX_CHECK(WWDG_ClearEarlyWakeupFlag());
    /* The main loop prints nothing after B1 (refreshes stopped), so the console is free. */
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
    if ((flags & RCC_CSR_BORRSTF) != 0U)
    {
        Ex_Print(" POWER (BOR)");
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

    EX_CHECK(RCC_GetClocks(EX_HSE_HZ, &clocks));
    EX_CHECK(WWDG_CalcTimeoutUs(clocks.pclk1_hz, WWDG_TIMEBASE, WWDG_COUNTER, &timeout_us));
    /* Time from 0x5F down to the reset; the window opens after timeout - closed. */
    EX_CHECK(WWDG_CalcTimeoutUs(clocks.pclk1_hz, WWDG_TIMEBASE, WWDG_WINDOW, &closed_us));
    Ex_Print("timeout ");
    Ex_PrintU32(timeout_us / 1000U);
    Ex_Print(" ms, window opens after ");
    Ex_PrintU32((timeout_us - closed_us) / 1000U);
    Ex_Print(" ms\r\n");

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_WWDG));
    EX_CHECK(WWDG_Config(WWDG_TIMEBASE, WWDG_WINDOW, 1U));
    EX_CHECK(NVIC_SetIrqPriority(WWDG_IRQn, 0U, 0U));
    EX_CHECK(WWDG_Enable(WWDG_COUNTER));   /* irreversible until the next reset */
    EX_CHECK(WWDG_ClearEarlyWakeupFlag()); /* after the enable (G4 header, T34) */
    EX_CHECK(NVIC_ClearPending(WWDG_IRQn));
    EX_CHECK(NVIC_Enable(WWDG_IRQn));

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
