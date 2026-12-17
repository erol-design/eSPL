/* SPDX-License-Identifier: MIT */
/* IWDG_Window: independent watchdog in window mode. A refresh is accepted only in the second half
 * of the period: too late resets the MCU (timeout), and so does too early (window). The main loop
 * refreshes every 750 ms; while B1 is held it refreshes 100 ms after the previous refresh,
 * which is too early: the IWDG resets the MCU at once. The reset cause is printed at start-up.
 *   LSI ~32 kHz, prescaler code 3 = /32 -> 1 ms per count; reload 1000 -> timeout 1001 ms;
 *   window 500 -> refresh allowed only while the counter is not above 500, i.e. 500..1001 ms after
 *   the previous refresh (nominal; LSI 29.5..34 kHz: window opens 470..542 ms, timeout
 *   941..1085 ms, so 750 ms is inside for every LSI).
 * Shows: RM0444 28.3.2 order: IWDG_Start, prescaler / reload, wait for the update, then
 * IWDG_SetWindow (BUSY until the earlier update is done; writing WINR reloads the counter). No
 * IWDG_Refresh right after the set-up: the counter is at 1000, above the window, and a refresh
 * there would already be "too early". Reset flags read and cleared at start-up. */
#include "ex_board.h"

#define IWDG_PRESCALER 3U /* /32 */
#define IWDG_RELOAD 1000U
#define IWDG_WINDOW 500U
#define REFRESH_MS 750U
#define EARLY_MS 100U

static void PrintResetCause(void)
{
    uint32_t flags = 0U;

    EX_CHECK(RCC_GetResetFlags(&flags));
    Ex_Print("reset cause:");
    if ((flags & RCC_CSR_IWDGRSTF) != 0U)
    {
        Ex_Print(" IWDG (refresh outside the window, or timeout)");
    }
    if ((flags & RCC_CSR_WWDGRSTF) != 0U)
    {
        Ex_Print(" WWDG");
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
    EX_CHECK(RCC_ClearResetFlags()); /* else the flags add up across resets */
}

int main(void)
{
    uint32_t timeout_us = 0U;
    uint32_t closed_us = 0U;
    uint32_t refreshes = 0U;

    Ex_Init();
    Ex_Print("\r\nIWDG_Window: refresh every 750 ms; hold B1 to refresh too early\r\n");
    PrintResetCause();

    EX_CHECK(IWDG_CalcTimeoutUs(IWDG_PRESCALER, IWDG_RELOAD, &timeout_us));
    /* The window opens after RLR - WINR counts; IWDG_CalcTimeoutUs counts reload + 1. */
    EX_CHECK(IWDG_CalcTimeoutUs(IWDG_PRESCALER, IWDG_RELOAD - IWDG_WINDOW - 1U, &closed_us));
    Ex_Print("window open from ");
    Ex_PrintU32(closed_us / 1000U);
    Ex_Print(" ms to ");
    Ex_PrintU32(timeout_us / 1000U);
    Ex_Print(" ms after a refresh (nominal LSI)\r\n");

    EX_CHECK(IWDG_Start()); /* irreversible until the next reset */
    EX_WAIT(IWDG_SetPrescalerReload(IWDG_PRESCALER, IWDG_RELOAD), 10U);
    EX_WAIT(IWDG_UpdateStatus(), 10U);
    EX_WAIT(IWDG_SetWindow(IWDG_WINDOW), 10U); /* also reloads the counter */
    EX_WAIT(IWDG_UpdateStatus(), 10U);

    for (;;)
    {
        if (Ex_ButtonPressed() != 0U)
        {
            Ex_Print("B1: refresh after 100 ms (window still closed) -> reset\r\n");
            Ex_DelayMs(EARLY_MS);
        }
        else
        {
            Ex_DelayMs(REFRESH_MS);
        }
        EX_CHECK(IWDG_Refresh());
        refreshes++;
        Ex_LedToggle();
        if ((refreshes % 4U) == 0U)
        {
            Ex_Print("refreshes: ");
            Ex_PrintU32(refreshes);
            Ex_Print("\r\n");
        }
    }
}
