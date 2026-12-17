/* SPDX-License-Identifier: MIT */
/* RTC_Alarm: two RTC alarms with interrupt on the LSE calendar.
 *   Alarm B: every date / time field masked, sub-second bits 7..0 compared with 127 -> matches
 *            once per second, in the middle of the second (a 1 Hz tick).
 *   Alarm A: only the seconds compared -> matches once a minute; the main loop moves it 10 s
 *            ahead after each match, so it fires every 10 s.
 * The calendar is set to 2026-01-01 12:00:00 at every start.
 * Clock: LSE 32768 Hz / (PREDIV_A 127 + 1) = 256 Hz ck_apre / (PREDIV_S 255 + 1) = 1 Hz ck_spre;
 * the sub-second counter SS counts 255 -> 0 inside each second, so SS = 127 is 0.5 s after the
 * second started.
 *
 * Shows: the init sequence of the RTC contract (DBP, LSE, RTCSEL, RTC APB clock, write
 * protection off, init mode entered with a bounded wait, prescaler, hour format before time and
 * alarms, exit, write protection on, RSF); interrupt path RTC -> EXTI line 17 (configurable:
 * rising trigger, interrupt mask) -> RTC_Alarm_IRQn, with the EXTI and NVIC pending bits cleared
 * before unmasking (KSM-12); the handler clears ALRAF / ALRBF and the EXTI pending bit; alarm
 * registers are written only with the alarm disabled (RTC_AlarmxConfig: WOULD_BLOCK until
 * ALRxWF); RTC_AlarmSetSubsecond after RTC_AlarmBConfig (which writes MASKSS = 0); alarms left
 * enabled by an earlier run (the RTC survives a reset) are disabled and their flags cleared
 * first; the RTC driver is not reentrant, so the main loop masks RTC_Alarm_IRQn around its own
 * RTC calls (caller duty: serialize with the ISR) instead of disabling every interrupt (EX_WAIT
 * needs SysTick). RTC_SCR: whether it is write-protected is not stated in the reference manual
 * text (driver contract open item); the handler clears the flags inside an
 * RTC_WriteProtectDisable / Enable pair. ES0431 2.2.8: PC13 (B1) is not used, it stays static
 * while the LSE runs. ES0431 2.1.3: the handler ends with a DSB; 2.2.7: ISB after WFI. */
#include "ex_board.h"

#define LSE_DRIVE 0U /* LSEDRV low; same value in all examples of the series */
#define EXTI_LINE_RTC_ALARM 17U
#define ALARM_A_STEP_S 10U
#define PREDIV_A 127U
#define PREDIV_S 255U

static volatile uint32_t g_ticks;    /* alarm B matches */
static volatile uint32_t g_alarms_a; /* alarm A matches */

void RTC_Alarm_IRQHandler(void);

void RTC_Alarm_IRQHandler(void)
{
    uint8_t a = 0U;
    uint8_t b = 0U;

    EX_CHECK(RTC_AlarmAFlag(&a));
    EX_CHECK(RTC_AlarmBFlag(&b));
    EX_CHECK(RTC_WriteProtectDisable());
    if (a != 0U)
    {
        EX_CHECK(RTC_AlarmAClearFlag());
        g_alarms_a++;
    }
    if (b != 0U)
    {
        EX_CHECK(RTC_AlarmBClearFlag());
        g_ticks++;
    }
    EX_CHECK(RTC_WriteProtectEnable());
    EX_CHECK(EXTI_ClearPending(EXTI_LINE_RTC_ALARM));
    __DSB(); /* ES0431 2.1.3 */
}

static void RtcLock(void)
{
    EX_CHECK(NVIC_Disable(RTC_Alarm_IRQn));
}

static void RtcUnlock(void)
{
    EX_CHECK(NVIC_Enable(RTC_Alarm_IRQn));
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
    EX_CHECK(RTC_SetPrescaler(PREDIV_A, PREDIV_S)); /* 32768 Hz -> 1 Hz */
    EX_CHECK(RTC_SetHourFormat(RTC_FORMAT_24H));
    EX_CHECK(RTC_SetTime(&time));
    EX_CHECK(RTC_SetDate(&date));
    EX_CHECK(RTC_ExitInit());
    EX_CHECK(RTC_WriteProtectEnable());
    EX_WAIT_FLAG(RTC_SyncReady(&ready), ready, 100U); /* shadow registers valid */
}

/* Alarm A at second 'second' of every minute. Call with RTC_Alarm_IRQn masked. */
static void AlarmAAt(uint8_t second)
{
    RTC_AlarmTypeDef alarm = {0U, 0U, 0U, 0U, 1U, 0U, 0U};

    alarm.seconds = second;
    alarm.mask = RTC_ALARM_MASK_MINUTES | RTC_ALARM_MASK_HOURS | RTC_ALARM_MASK_DATE;
    EX_CHECK(RTC_WriteProtectDisable());
    EX_CHECK(RTC_AlarmADisable());
    EX_WAIT(RTC_AlarmAConfig(&alarm), 10U); /* WOULD_BLOCK until ALRAWF */
    EX_CHECK(RTC_AlarmAEnable(1U));         /* STATE if ALRAF were still set */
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
    EX_WAIT(RTC_AlarmSetSubsecond(1U, PREDIV_S / 2U, 8U), 10U); /* SS[7:0] == 127 */
    EX_CHECK(RTC_AlarmBEnable(1U));
    EX_CHECK(RTC_WriteProtectEnable());
    AlarmAAt((uint8_t)ALARM_A_STEP_S);

    EX_CHECK(EXTI_ClearPending(EXTI_LINE_RTC_ALARM));
    EX_CHECK(EXTI_LineConfig(EXTI_LINE_RTC_ALARM, EXTI_TRIGGER_RISING, EXTI_MODE_INTERRUPT));
    EX_CHECK(NVIC_SetIrqPriority(RTC_Alarm_IRQn, 1U, 0U));
    /* An alarm still running from before the reset may have latched the NVIC pending bit
     * before its flag was cleared above (NVIC_Enable caller duty). */
    EX_CHECK(NVIC_ClearPending(RTC_Alarm_IRQn));
    RtcUnlock();
}

int main(void)
{
    uint32_t ticks_shown = 0U;
    uint32_t alarms_shown = 0U;

    Ex_Init();
    Ex_Print("\r\nRTC_Alarm: alarm B every second (at .5 s), alarm A every 10 s\r\n");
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
        __WFI(); /* Sleep until the next interrupt (SysTick or alarm) */
        __ISB(); /* ES0431 2.2.7: wrong fetch after Sleep with DBG_SLEEP set by a debugger */
    }
}
