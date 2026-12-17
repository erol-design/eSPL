/* SPDX-License-Identifier: MIT */
/* PWR_StopWakeup: the MCU enters Stop 1 and is woken either by the RTC wake-up timer (every 5 s)
 * or by the user button B1 (PC13, rising edge = press). After each wake-up the source and a
 * counter are printed, then the MCU goes back to Stop after 1 s.
 *
 * RTC wake-up timer: RTCCLK = LSE 32.768 kHz, reset prescalers (127 + 1) x (255 + 1) give the
 * 1 Hz ck_spre; WUCKSEL 4 (ck_spre) with WUT 4 -> one event every (4 + 1) x 1 s = 5 s. The
 * calendar is not set: the wake-up timer runs without it.
 *
 * Shows:
 *  - the wake-up path of each source: RTC wake-up -> EXTI line 20 (configurable: rising trigger
 *    and interrupt mask, RM0440 EXTI line table) -> RTC_WKUP_IRQn; PC13 -> SYSCFG EXTICR -> EXTI
 *    line 13 (rising edge) -> EXTI15_10_IRQn. Both handlers clear their own flags (WUTF, EXTI
 *    PR1); the pending bits are cleared before the lines are unmasked and the NVIC pending bits
 *    before NVIC_Enable (KSM-12);
 *  - Stop entry is the caller's: PWR_SetLowPowerMode only selects LPMS, the example sets
 *    SCB_SCR.SLEEPDEEP and executes WFI. Before that the console has sent its last frame
 *    (Ex_ConsoleIdle, CCL-2 PWR-04: the LPUART kernel clock stops in Stop and a frame would be
 *    cut) and LD2 is switched off (CCL-2 PWR-06b: the pin keeps its level in Stop);
 *  - g_wake is tested with PRIMASK = 1: an interrupt between the test and WFI stays pending and
 *    makes WFI return at once. WFI also returns for a SysTick that was pending at entry (no Stop
 *    then): the loop enters again until a wake-up handler ran (CCL-2 PWR-03b);
 *  - after Stop 1 the system clock is HSI16 (RCC_CFGR.STOPWUCK = 0); this example runs on HSI16
 *    all the time, so nothing has to be restored (CCL-2 PWR-02a). SysTick stops in Stop:
 *    Ex_Millis does not count the time spent there;
 *  - ERRATA ES0431 2.2.7: with DBG_STOP set by a debugger a wrong flash fetch can follow the
 *    wake-up: an ISB right after WFI. ES0431 2.1.3: the handlers end with a DSB. ES0431 2.2.8:
 *    pressing B1 toggles PC13, which can disturb the running LSE crystal (no workaround); it is
 *    acceptable for a wake-up demo, not for a precise calendar.
 * RTC_SCR: the reference manual text does not say whether it is write-protected (driver contract
 * open item), so the handler clears WUTF inside an RTC_WriteProtectDisable / Enable pair.
 * Debugger: in Stop the debug connection drops unless DBGMCU_CR.DBG_STOP is set (not done
 * here). */
#include "ex_board.h"

#define RTC_WKUP_EXTI_LINE 20U /* RTC wake-up timer, configurable line */
#define BUTTON_LINE EX_BUTTON_PIN
#define WAKE_RTC 1U
#define WAKE_BUTTON 2U
#define LSE_DRIVE 0U       /* LSEDRV low; same value in all examples of the series */
#define WUCKSEL_CK_SPRE 4U /* 1 Hz */
#define WAKEUP_RELOAD 4U   /* WUT + 1 = 5 periods of 1 s */

static volatile uint32_t g_wake;

void RTC_WKUP_IRQHandler(void);
void EXTI15_10_IRQHandler(void);

void RTC_WKUP_IRQHandler(void)
{
    uint8_t set = 0U;

    EX_CHECK(RTC_WakeupFlag(&set));
    if (set != 0U)
    {
        EX_CHECK(RTC_WriteProtectDisable());
        EX_CHECK(RTC_WakeupClearFlag());
        EX_CHECK(RTC_WriteProtectEnable());
        g_wake |= WAKE_RTC;
    }
    /* The EXTI line latches the RTC event in PR1 as well: clear it, else the IRQ repeats. */
    EX_CHECK(EXTI_ClearPending(RTC_WKUP_EXTI_LINE));
    __DSB(); /* ES0431 2.1.3 */
}

void EXTI15_10_IRQHandler(void)
{
    uint8_t pending = 0U;

    EX_CHECK(EXTI_GetPending(BUTTON_LINE, &pending));
    if (pending != 0U)
    {
        EX_CHECK(EXTI_ClearPending(BUTTON_LINE));
        g_wake |= WAKE_BUTTON;
    }
    __DSB(); /* ES0431 2.1.3 */
}

static void RtcWakeupInit(void)
{
    uint8_t ready = 0U;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_RTCAPB));
    EX_CHECK(PWR_SetBackupAccess(1U));         /* DBP = 1: RCC_BDCR and RTC writable */
    EX_WAIT(RTC_LSEStart(LSE_DRIVE, 0U), 10U); /* BUSY: LSERDY still falling after LSEON = 0 */
    EX_WAIT_FLAG(RTC_LSEReady(&ready), ready, 5000U); /* crystal start-up up to ~2 s */
    EX_WAIT(RTC_ClockConfig(RTC_CLOCK_LSE), 10U);     /* STATE: RTCSEL set to another source */

    EX_CHECK(RTC_WriteProtectDisable());
    /* The backup domain survives a reset: a wake-up timer left running by the previous run
     * must be stopped before WUCKSEL / WUT can be written (WUTE = 1 -> STATE). */
    EX_CHECK(RTC_WakeupDisable());
    EX_WAIT(RTC_WakeupConfig(WUCKSEL_CK_SPRE, WAKEUP_RELOAD), 100U); /* WOULD_BLOCK until WUTWF */
    EX_CHECK(RTC_WakeupClearFlag());
    EX_WAIT(RTC_WakeupEnable(1U), 100U);
    EX_CHECK(RTC_WriteProtectEnable());

    EX_CHECK(EXTI_ClearPending(RTC_WKUP_EXTI_LINE));
    EX_CHECK(EXTI_LineConfig(RTC_WKUP_EXTI_LINE, EXTI_TRIGGER_RISING, EXTI_MODE_INTERRUPT));
    EX_CHECK(NVIC_SetIrqPriority(RTC_WKUP_IRQn, 1U, 0U));
    EX_CHECK(NVIC_ClearPending(RTC_WKUP_IRQn));
    EX_CHECK(NVIC_Enable(RTC_WKUP_IRQn));
}

static void ButtonWakeupInit(void)
{
    /* PC13 is already an input (Ex_Init); EXTICR needs the SYSCFG clock. */
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_SYSCFG));
    EX_CHECK(EXTI_SetGpioSource(EX_BUTTON_PORT, BUTTON_LINE));
    EX_CHECK(EXTI_ClearPending(BUTTON_LINE));
    EX_CHECK(EXTI_LineConfig(BUTTON_LINE, EXTI_TRIGGER_RISING, EXTI_MODE_INTERRUPT));
    EX_CHECK(NVIC_SetIrqPriority(EXTI15_10_IRQn, 1U, 0U));
    EX_CHECK(NVIC_ClearPending(EXTI15_10_IRQn));
    EX_CHECK(NVIC_Enable(EXTI15_10_IRQn));
}

static uint32_t EnterStop1(void)
{
    uint32_t t0 = Ex_Millis();
    uint32_t wake;

    /* Last console frame out before the clocks stop (TC is cleared by every write). */
    while (Ex_ConsoleIdle() == 0U)
    {
        if (Ex_Expired(t0, 10U) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
    }
    Ex_Led(0U);

    EX_CHECK(PWR_SetLowPowerMode(PWR_LPM_STOP1));
    SCB->SCR |= SCB_SCR_SLEEPDEEP_Msk;
    __disable_irq();
    g_wake = 0U;
    while (g_wake == 0U)
    {
        __WFI();
        __ISB();        /* ES0431 2.2.7 */
        __enable_irq(); /* the pending handler (wake-up source or SysTick) runs here */
        __disable_irq();
    }
    wake = g_wake;
    __enable_irq();
    SCB->SCR &= ~SCB_SCR_SLEEPDEEP_Msk; /* the 1 ms delays below are plain Sleep/Run again */
    return wake;
}

int main(void)
{
    uint32_t count = 0U;

    Ex_Init();
    Ex_Print("\r\nPWR_StopWakeup: Stop 1, wake by RTC (5 s) or B1\r\n");

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_PWR)); /* PWR driver caller duty */
    RtcWakeupInit();
    ButtonWakeupInit();

    for (;;)
    {
        uint32_t wake;

        Ex_Print("entering Stop 1\r\n");
        wake = EnterStop1();
        count++;
        Ex_Led(1U);
        Ex_Print("wake-up ");
        Ex_PrintU32(count);
        Ex_Print(" by");
        if ((wake & WAKE_RTC) != 0U)
        {
            Ex_Print(" RTC");
        }
        if ((wake & WAKE_BUTTON) != 0U)
        {
            Ex_Print(" B1");
        }
        Ex_Print("\r\n");
        Ex_DelayMs(1000U);
    }
}
