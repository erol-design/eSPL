/* SPDX-License-Identifier: MIT */
/* RTC_Alarm: two RTC alarms with interrupt on the LSE calendar.
 *   Alarm B: every field masked -> matches every second (a 1 Hz tick).
 *   Alarm A: only the seconds compared -> matches once a minute; the main loop moves it 10 s
 *            ahead after each match, so it fires every 10 s.
 * The calendar is set to 12:00:00 at every start.
 * Shows: interrupt path RTC -> EXTI line 19 (direct line: interrupt mode, no trigger, no
 * pending bit in EXTI) -> RTC_TAMP_IRQn; the handler clears ALRAF / ALRBF; alarm registers are
 * written only with the alarm disabled (RTC_AlarmAConfig: WOULD_BLOCK until ALRAWF); alarms left
 * enabled by an earlier run (the RTC survives a reset) are disabled first; the RTC driver is not
 * reentrant, so the main loop masks RTC_TAMP_IRQn around its own RTC calls (caller duty: serialize
 * with the ISR) instead of disabling every interrupt (the EX_WAIT time bound needs SysTick).
 * ES0548 2.2.6: PC13 (button) is kept still while the LSE runs. */
#include "ex_board.h"

#define LSE_DRIVE 1U
#define EXTI_LINE_RTC 19U
#define ALARM_A_STEP_S 10U

static volatile uint32_t g_ticks;    /* alarm B matches */
static volatile uint32_t g_alarms_a; /* alarm A matches */

void RTC_TAMP_IRQHandler(void);

void RTC_TAMP_IRQHandler(void)
{
    uint8_t set = 0U;

    EX_CHECK(RTC_AlarmAFlag(&set));
    if (set != 0U)
    {
        EX_CHECK(RTC_AlarmAClearFlag());
        g_alarms_a++;
    }
    EX_CHECK(RTC_AlarmBFlag(&set));
    if (set != 0U)
    {
        EX_CHECK(RTC_AlarmBClearFlag());
        g_ticks++;
    }
}

static void RtcLock(void)
{
    EX_CHECK(NVIC_Disable(RTC_TAMP_IRQn));
}

static void RtcUnlock(void)
{
    EX_CHECK(NVIC_Enable(RTC_TAMP_IRQn));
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
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_RTCAPB));
    EX_CHECK(PWR_SetBackupAccess(1U));
    EX_WAIT(RTC_LSEStart(LSE_DRIVE, 0U), 10U); /* BUSY: LSERDY still falling after LSEON = 0 */
    EX_WAIT_FLAG(RTC_LSEReady(&ready), ready, 3000U);
    EX_WAIT(RTC_ClockConfig(RTC_CLOCK_LSE), 10U);

    EX_CHECK(RTC_WriteProtectDisable());
    EX_WAIT(RTC_EnterInit(), 1100U);
    EX_WAIT_FLAG(RTC_InitReady(&ready), ready, 100U);
    EX_CHECK(RTC_SetPrescaler(127U, 255U)); /* 32768 Hz -> 1 Hz */
    EX_CHECK(RTC_SetHourFormat(RTC_FORMAT_24H));
    EX_CHECK(RTC_SetTime(&time));
    EX_CHECK(RTC_SetDate(&date));
    EX_CHECK(RTC_ExitInit());
    EX_CHECK(RTC_WriteProtectEnable());
}

/* Alarm A at second 'second' of every minute. Call with RTC_TAMP_IRQn masked. */
static void AlarmAAt(uint8_t second)
{
    RTC_AlarmTypeDef alarm = {0U, 0U, 0U, 0U, 1U, 0U, 0U};

    alarm.seconds = second;
    alarm.mask = RTC_ALARM_MASK_MINUTES | RTC_ALARM_MASK_HOURS | RTC_ALARM_MASK_DATE;
    EX_CHECK(RTC_WriteProtectDisable());
    EX_CHECK(RTC_AlarmADisable());
    EX_WAIT(RTC_AlarmAConfig(&alarm), 10U); /* WOULD_BLOCK until ALRAWF */
    EX_CHECK(RTC_AlarmAEnable(1U));
    EX_CHECK(RTC_WriteProtectEnable());
}

static void AlarmsInit(void)
{
    RTC_AlarmTypeDef every_second = {0U, 0U, 0U, 0U, 1U, 0U, RTC_ALARM_MASK_ALL};

    EX_CHECK(RTC_WriteProtectDisable());
    EX_CHECK(RTC_AlarmBDisable()); /* may still run from before the reset */
    EX_CHECK(RTC_AlarmBClearFlag());
    EX_CHECK(RTC_AlarmADisable());
    EX_CHECK(RTC_AlarmAClearFlag());
    EX_WAIT(RTC_AlarmBConfig(&every_second), 10U);
    EX_CHECK(RTC_AlarmBEnable(1U));
    EX_CHECK(RTC_WriteProtectEnable());
    AlarmAAt((uint8_t)ALARM_A_STEP_S);

    EX_CHECK(EXTI_LineConfig(EXTI_LINE_RTC, EXTI_TRIGGER_NONE, EXTI_MODE_INTERRUPT));
    EX_CHECK(NVIC_SetIrqPriority(RTC_TAMP_IRQn, 1U));
    /* An alarm still running from before the reset may have latched the NVIC pending bit
     * before its flag was cleared above (NVIC_Enable caller duty). */
    EX_CHECK(NVIC_ClearPending(RTC_TAMP_IRQn));
    RtcUnlock();
}

int main(void)
{
    uint32_t ticks_shown = 0U;
    uint32_t alarms_shown = 0U;

    Ex_Init();
    Ex_Print("\r\nRTC_Alarm: alarm B every second, alarm A every 10 s\r\n");
    RtcStart();
    AlarmsInit();

    for (;;)
    {
        uint32_t ticks = g_ticks;
        uint32_t alarms = g_alarms_a;

        if ((ticks != ticks_shown) || (alarms != alarms_shown))
        {
            RTC_TimeTypeDef time;
            RTC_DateTypeDef date;

            RtcLock();
            EX_WAIT(RTC_GetTimeDate(&time, &date), 1100U);
            if (alarms != alarms_shown)
            {
                AlarmAAt((uint8_t)((time.seconds + ALARM_A_STEP_S) % 60U));
            }
            RtcUnlock();

            Print2(time.hours);
            Ex_Print(":");
            Print2(time.minutes);
            Ex_Print(":");
            Print2(time.seconds);
            if (ticks != ticks_shown)
            {
                Ex_Print("  B");
                Ex_LedToggle();
            }
            if (alarms != alarms_shown)
            {
                Ex_Print("  A, next at :");
                Print2((time.seconds + ALARM_A_STEP_S) % 60U);
            }
            Ex_Print("\r\n");
            ticks_shown = ticks;
            alarms_shown = alarms;
        }
        __WFI();
    }
}
