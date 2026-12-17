/* SPDX-License-Identifier: MIT */
/* PWR_StopWakeup: the MCU enters Stop 1 and is woken either by the RTC wake-up timer (every 5 s)
 * or by the user button B1 (falling edge). After each wake-up the source and a counter are
 * printed, then the MCU goes back to Stop after 1 s.
 *
 * RTC wake-up timer: RTCCLK = LSE 32.768 kHz, reset prescalers (127 + 1) x (255 + 1) give the
 * 1 Hz ck_spre; WUCKSEL 4 (ck_spre) with WUT 4 -> one event every 5 s. The calendar is not set:
 * the wake-up timer runs without it.
 *
 * Shows:
 *  - the wake-up path of each source: RTC -> EXTI line 19 (direct line, interrupt mask only) ->
 *    RTC_TAMP_IRQn; PC13 -> EXTI line 13 (configurable, falling edge) -> EXTI4_15_IRQn. Both
 *    handlers clear their own flag (driver caller duty);
 *  - Stop entry is the caller's: PWR_SetLowPowerMode only selects LPMS, the example sets
 *    SCB_SCR.SLEEPDEEP and executes WFI. The console must have sent its last frame first
 *    (USART_TxComplete), else the frame is cut when the clocks stop;
 *  - WFI returns also for a SysTick interrupt that was pending at entry (no Stop then): the
 *    loop enters again until one of the two wake-up handlers ran;
 *  - after Stop 1 the system clock is HSISYS (HSI16) again (STOPWUCK = 0); this example runs on
 *    HSI16 all the time, so nothing has to be restored. SysTick is stopped in Stop: Ex_Millis
 *    does not count the time spent there;
 *  - ERRATA ES0548 2.2.4: Stop needs HSIDIV = 1 (reset value; PWR_SetLowPowerMode checks it).
 *    ES0548 2.2.12: Stop 1 must last at least 400 us (entry to exit). The RTC wakes after 5 s;
 *    a B1 press within 400 us of the entry is not guarded here (no low-power-run step).
 *    ES0548 2.2.6: pressing B1 toggles PC13, which may disturb the LSE crystal; acceptable for a
 *    wake-up timer demo, not for a precise calendar.
 * Debugger: in Stop the debug connection drops unless DBG_CR.DBG_STOP is set (not done here). */
#include "ex_board.h"

#define RTC_EXTI_LINE 19U /* RTC wake-up timer, direct line (RM0444 Table 65) */
#define BUTTON_LINE EX_BUTTON_PIN
#define WAKE_RTC 1U
#define WAKE_BUTTON 2U
#define LSE_DRIVE 1U
#define WUCKSEL_CK_SPRE 4U /* 1 Hz */
#define WAKEUP_RELOAD 4U   /* WUT + 1 = 5 periods of 1 s */

static volatile uint32_t g_wake;

void RTC_TAMP_IRQHandler(void);
void EXTI4_15_IRQHandler(void);

void RTC_TAMP_IRQHandler(void)
{
    uint8_t set = 0U;

    EX_CHECK(RTC_WakeupFlag(&set));
    if (set != 0U)
    {
        EX_CHECK(RTC_WakeupClearFlag());
        g_wake |= WAKE_RTC;
    }
}

void EXTI4_15_IRQHandler(void)
{
    uint8_t rising = 0U;
    uint8_t falling = 0U;

    EX_CHECK(EXTI_GetPendingEdges(BUTTON_LINE, &rising, &falling));
    EX_CHECK(EXTI_ClearPending(BUTTON_LINE));
    if (falling != 0U)
    {
        g_wake |= WAKE_BUTTON;
    }
}

static void RtcWakeupInit(void)
{
    uint8_t ready = 0U;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_RTCAPB));
    EX_CHECK(PWR_SetBackupAccess(1U));         /* DBP = 1: RCC_BDCR and RTC writable */
    EX_WAIT(RTC_LSEStart(LSE_DRIVE, 0U), 10U); /* BUSY: LSERDY still falling after LSEON = 0 */
    EX_WAIT_FLAG(RTC_LSEReady(&ready), ready, 3000U); /* crystal start-up up to ~2 s */
    EX_WAIT(RTC_ClockConfig(RTC_CLOCK_LSE), 10U);

    EX_CHECK(RTC_WriteProtectDisable());
    /* The backup domain survives a reset: a wake-up timer left running by the previous run
     * must be stopped before WUCKSEL / WUT can be written (WUTE = 1 -> STATE). */
    EX_CHECK(RTC_WakeupDisable());
    EX_WAIT(RTC_WakeupConfig(WUCKSEL_CK_SPRE, WAKEUP_RELOAD), 100U); /* WOULD_BLOCK until WUTWF */
    EX_CHECK(RTC_WakeupClearFlag());
    EX_WAIT(RTC_WakeupEnable(1U), 100U);
    EX_CHECK(RTC_WriteProtectEnable());

    EX_CHECK(EXTI_LineConfig(RTC_EXTI_LINE, EXTI_TRIGGER_NONE, EXTI_MODE_INTERRUPT));
    EX_CHECK(NVIC_ClearPending(RTC_TAMP_IRQn));
    EX_CHECK(NVIC_SetIrqPriority(RTC_TAMP_IRQn, 1U));
    EX_CHECK(NVIC_Enable(RTC_TAMP_IRQn));
}

static void ButtonWakeupInit(void)
{
    EX_CHECK(EXTI_SetGpioSource(EX_BUTTON_PORT, BUTTON_LINE));
    EX_CHECK(EXTI_ClearPending(BUTTON_LINE));
    EX_CHECK(EXTI_LineConfig(BUTTON_LINE, EXTI_TRIGGER_FALLING, EXTI_MODE_INTERRUPT));
    EX_CHECK(NVIC_ClearPending(EXTI4_15_IRQn));
    EX_CHECK(NVIC_SetIrqPriority(EXTI4_15_IRQn, 1U));
    EX_CHECK(NVIC_Enable(EXTI4_15_IRQn));
}

static uint32_t EnterStop1(void)
{
    uint8_t done = 0U;
    uint32_t wake;

    /* Last console frame out before the clocks stop (TC is cleared by every TDR write). */
    EX_WAIT_FLAG(USART_TxComplete(EX_CONSOLE, &done), done, 10U);
    Ex_Led(0U);

    EX_CHECK(PWR_SetLowPowerMode(PWR_LPM_STOP1));
    SCB->SCR |= SCB_SCR_SLEEPDEEP_Msk;
    /* g_wake is tested with PRIMASK = 1: a wake-up interrupt between the test and WFI stays
     * pending and makes WFI return at once (it runs at __enable_irq), instead of the event being
     * handled just before WFI and the MCU then sleeping until the next one. */
    __disable_irq();
    g_wake = 0U;
    while (g_wake == 0U)
    {
        __WFI();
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
