/* SPDX-License-Identifier: MIT */
/* RTC_WakeupTimer: the RTC wake-up timer brings the MCU out of Stop 1 once per second; after
 * each wake-up the calendar time is printed, then the MCU stops again.
 *   Wake-up clock RTCCLK / 16 = 32768 / 16 = 2048 Hz (WUCKSEL = 0), reload 2047 -> period
 *   (2047 + 1) / 2048 Hz = 1 s.
 * The calendar is set to 2026-01-01 12:00:00 at every start.
 *
 * Shows: the wake-up timer reload written only with WUTE = 0 (RTC_WakeupConfig: WOULD_BLOCK until
 * WUTWF); a stale WUTF cleared before the interrupt is enabled; interrupt / wake-up path RTC ->
 * EXTI line 20 (configurable: rising trigger, interrupt mask) -> RTC_WKUP_IRQn, EXTI and NVIC
 * pending bits cleared before unmasking (KSM-12); after Stop the calendar shadow registers are
 * stale: RTC_ClearSync, then a bounded wait for RSF (RTC_SyncReady) before RTC_GetTimeDate
 * (RTC_ClearSync caller duty); the console drained before Stop (Ex_ConsoleIdle: the LPUART kernel
 * clock stops in Stop); the RTC driver is not reentrant, so the main loop masks RTC_WKUP_IRQn
 * around its own RTC calls. After Stop 1 SYSCLK is HSI16 again (STOPWUCK = 0), the clock this
 * example uses throughout. RTC_SCR: whether it is write-protected is not stated in the reference
 * manual text (driver contract open item); the handler clears WUTF inside an
 * RTC_WriteProtectDisable / Enable pair. ES0431 2.2.7: ISB after WFI; 2.1.3: DSB at the end of
 * the handler; 2.2.8: PC13 (B1) is not used, it stays static while the LSE runs.
 * Debugger: run without a debug session (the connection drops in Stop). */
#include "ex_board.h"

#define LSE_DRIVE 0U /* LSEDRV low; same value in all examples of the series */
#define EXTI_LINE_RTC_WKUP 20U
#define WAKEUP_CLOCK_DIV16 0U /* WUCKSEL = 000: RTCCLK / 16 */
#define WAKEUP_RELOAD 2047U   /* (2047 + 1) / 2048 Hz = 1 s */

static volatile uint32_t g_wakeups;

void RTC_WKUP_IRQHandler(void);

void RTC_WKUP_IRQHandler(void)
{
    uint8_t set = 0U;

    EX_CHECK(RTC_WakeupFlag(&set));
    if (set != 0U)
    {
        EX_CHECK(RTC_WriteProtectDisable());
        EX_CHECK(RTC_WakeupClearFlag());
        EX_CHECK(RTC_WriteProtectEnable());
        g_wakeups++;
    }
    EX_CHECK(EXTI_ClearPending(EXTI_LINE_RTC_WKUP));
    __DSB(); /* ES0431 2.1.3 */
}

static void Print2(uint32_t v)
{
    if (v < 10U)
    {
        Ex_Print("0");
    }
    Ex_PrintU32(v);
}

static void RtcStart(void)
{
    RTC_TimeTypeDef time = {12U, 0U, 0U, 0U};
    RTC_DateTypeDef date = {26U, 1U, 1U, 4U}; /* 2026-01-01, Thursday */
    uint8_t ready = 0U;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_PWR));
    EX_CHECK(PWR_SetBackupAccess(1U));
    EX_WAIT(RTC_LSEStart(LSE_DRIVE, 0U), 10U); /* BUSY: LSERDY still falling after LSEON = 0 */
    EX_WAIT_FLAG(RTC_LSEReady(&ready), ready, 5000U);
    EX_WAIT(RTC_ClockConfig(RTC_CLOCK_LSE), 10U);
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_RTCAPB));

    EX_CHECK(RTC_WriteProtectDisable());
    EX_WAIT(RTC_EnterInit(), 1100U); /* ES0431 2.10.1: WOULD_BLOCK while RSF = 0 */
    EX_WAIT_FLAG(RTC_InitReady(&ready), ready, 100U);
    EX_CHECK(RTC_SetPrescaler(127U, 255U)); /* 32768 Hz -> 1 Hz */
    EX_CHECK(RTC_SetHourFormat(RTC_FORMAT_24H));
    EX_CHECK(RTC_SetTime(&time));
    EX_CHECK(RTC_SetDate(&date));
    EX_CHECK(RTC_ExitInit());
    EX_CHECK(RTC_WriteProtectEnable());
}

static void WakeupInit(void)
{
    EX_CHECK(RTC_WriteProtectDisable());
    EX_CHECK(RTC_WakeupDisable()); /* may still run from before the reset */
    EX_WAIT(RTC_WakeupConfig(WAKEUP_CLOCK_DIV16, WAKEUP_RELOAD), 10U);
    EX_CHECK(RTC_WakeupClearFlag());
    EX_WAIT(RTC_WakeupEnable(1U), 10U);
    EX_CHECK(RTC_WriteProtectEnable());

    EX_CHECK(EXTI_ClearPending(EXTI_LINE_RTC_WKUP));
    EX_CHECK(EXTI_LineConfig(EXTI_LINE_RTC_WKUP, EXTI_TRIGGER_RISING, EXTI_MODE_INTERRUPT));
    EX_CHECK(NVIC_SetIrqPriority(RTC_WKUP_IRQn, 1U, 0U));
    /* A wake-up timer still running from before the reset may have latched the NVIC pending
     * bit before WUTF was cleared above (NVIC_Enable caller duty). */
    EX_CHECK(NVIC_ClearPending(RTC_WKUP_IRQn));
    EX_CHECK(NVIC_Enable(RTC_WKUP_IRQn));
}

/* Calendar read after a Stop wake-up. RTC_WKUP_IRQn is masked: the driver is not reentrant. */
static void PrintTime(void)
{
    RTC_TimeTypeDef time;
    RTC_DateTypeDef date;
    uint8_t synced = 0U;

    EX_CHECK(NVIC_Disable(RTC_WKUP_IRQn));
    EX_CHECK(RTC_WriteProtectDisable());
    EX_CHECK(RTC_ClearSync()); /* shadow registers were not updated in Stop */
    EX_CHECK(RTC_WriteProtectEnable());
    EX_WAIT_FLAG(RTC_SyncReady(&synced), synced, 100U); /* RSF within two RTCCLK periods */
    EX_WAIT(RTC_GetTimeDate(&time, &date), 10U);
    EX_CHECK(NVIC_Enable(RTC_WKUP_IRQn));

    Print2(time.hours);
    Ex_Print(":");
    Print2(time.minutes);
    Ex_Print(":");
    Print2(time.seconds);
}

int main(void)
{
    uint32_t shown = 0U;

    Ex_Init();
    Ex_Print("\r\nRTC_WakeupTimer: Stop 1, RTC wake-up timer every second\r\n");
    RtcStart();
    WakeupInit();
    EX_CHECK(PWR_SetLowPowerMode(PWR_LPM_STOP1)); /* used at the next deep sleep */

    for (;;)
    {
        uint32_t now = g_wakeups;
        uint32_t t0;

        if (now != shown)
        {
            shown = now;
            PrintTime();
            Ex_Print("  wake-up ");
            Ex_PrintU32(shown);
            Ex_Print("\r\n");
            Ex_LedToggle();
        }
        /* Drain the console: in Stop the LPUART kernel clock stops and a frame would be cut. */
        t0 = Ex_Millis();
        while (Ex_ConsoleIdle() == 0U)
        {
            if (Ex_Expired(t0, 10U) != 0U)
            {
                Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
            }
        }
        SCB->SCR |= SCB_SCR_SLEEPDEEP_Msk;
        /* Test with PRIMASK = 1: a wake-up that came after the read at the top of the loop stays
         * pending, so WFI returns at once instead of sleeping until the next wake-up. */
        __disable_irq();
        if (g_wakeups == shown)
        {
            __WFI();
            __ISB(); /* ES0431 2.2.7 */
        }
        __enable_irq(); /* the pending handler runs here */
        SCB->SCR &= ~SCB_SCR_SLEEPDEEP_Msk;
    }
}
