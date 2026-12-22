#ifndef M460_RTC_H
#define M460_RTC_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* RTC driver: calendar, alarm, periodic tick, frequency compensation, spare registers (TRM
 * M463/M467 Rev 1.03 section 6.16, Docs/v0.1_RTC_CONTRACT.md).
 *
 * Bring-up: CLK_PERIPH_RTC clock, LXT or LIRC running (CLK), then RTC_Init (poll while SPL_BUSY).
 * The calendar keeps running over every reset and on VBAT: RTC_Init never sets the time.
 * RTC_GetDateTime after a first power-up gives the reset date 2015-08-08; whether the time was ever
 * set is known only to the application (a spare register is the usual mark).
 *
 * 24-hour format only. Years 2000..2099. Not in v0.1: 12-hour format, daylight saving bits, tamper
 * pins, RTC control of PF4..PF11, LIRC32K source.
 * PF4..PF11: when an RTC register was written, the chip sets RTC_LXTCTL.IOCTLSEL at power-down
 * entry and leaves it set after the wake-up (TRM p. 1012). The pins then follow the RTC domain and
 * GPIO_Init on them answers OK without effect; no function of v0.1 clears the bit.
 *
 * Check level: NULL and module clock checks are FULL only. Calendar values, event masks, the
 * state of the RTC and the order of the calls are checked at every level.
 *
 * Concurrency: RTC_GetDateTime, RTC_ReadFlags and RTC_ClearFlags (one store) may run in an
 * interrupt handler. A RTC_GetDateTime that interrupts RTC_SetDateTime can see the new time with
 * the old date. Everything else: one context. */

#define RTC_SOURCE_LXT 0U /* 32.768 kHz crystal */
/* 10 kHz internal RC: the RTC still divides by 32768, so one second of the calendar and every tick
 * period lasts about 3.3 times longer. Only for a slow wake-up without a crystal. */
#define RTC_SOURCE_LIRC 1U

#define RTC_WEEKDAY_SUNDAY 0U
#define RTC_WEEKDAY_SATURDAY 6U

typedef struct
{
    uint32_t year;   /* 2000..2099 */
    uint32_t month;  /* 1..12 */
    uint32_t day;    /* 1..28, 29, 30, 31 by month */
    uint32_t hour;   /* 0..23 */
    uint32_t minute; /* 0..59 */
    uint32_t second; /* 0..59 */
    uint32_t
        weekday; /* 0 Sunday .. 6; result of RTC_GetDateTime (7 read is HW), ignored as input */
} RTC_DateTimeTypeDef;

/* Alarm repetition: which fields of the alarm time count. */
#define RTC_ALARM_ONCE 0U   /* date and time, must be in the future */
#define RTC_ALARM_DAILY 1U  /* hour, minute, second */
#define RTC_ALARM_HOURLY 2U /* minute, second */
#define RTC_ALARM_MINUTE 3U /* second */

/* Tick period. */
#define RTC_TICK_1_S 0U
#define RTC_TICK_1_2_S 1U
#define RTC_TICK_1_4_S 2U
#define RTC_TICK_1_8_S 3U
#define RTC_TICK_1_16_S 4U
#define RTC_TICK_1_32_S 5U
#define RTC_TICK_1_64_S 6U
#define RTC_TICK_1_128_S 7U

#define RTC_EVENT_ALARM RTC_INTSTS_ALMIF_Msk
#define RTC_EVENT_TICK RTC_INTSTS_TICKIF_Msk
#define RTC_EVENTS_ALL (RTC_EVENT_ALARM | RTC_EVENT_TICK)

/* Measured frequency of the 32 kHz source in 1/64 Hz. */
#define RTC_FREQUENCY_MIN (32752U * 64U)
#define RTC_FREQUENCY_MAX ((32783U * 64U) + 63U)

#define RTC_SPARE_COUNT 20U

#ifdef __cplusplus
extern "C"
{
#endif

/* Selects the clock source and makes the RTC leave its reset state. A running RTC keeps its time.
 * PARAM: source is not RTC_SOURCE_*.
 * STATE: the module clock is off (FULL); the source does not run (LXTSTB / LIRCSTB).
 * BUSY: the RTC is not active yet; call again.
 * HW: the source selection does not read back.
 * State on failure: PARAM and STATE write nothing. HW: there is no mark: a calendar that already
 * runs goes on, with its old source, and takes settings as before; one that is not active refuses
 * them.
 * Caller: bound the polling. Interrupt enables, alarm and tick also survive a reset of the chip:
 * RTC_DisableInterrupts(RTC_EVENTS_ALL) before RTC_IRQn is enabled, unless they are wanted. */
/* Level: PARAM[r] STATE[F,r] HW[r] BUSY[r] */
SPL_Status RTC_Init(uint32_t source);

/* Sets calendar and time; the weekday is calculated.
 * PARAM: dateTime is NULL (FULL); a value does not exist in the calendar.
 * STATE: the module clock is off (FULL); the RTC is not active.
 * BUSY: midnight passed during the call (while writing or reading back); the date may be one day
 * behind: call again with a fresh time.
 * HW: the date does not read back; the time is not valid.
 * State on failure: PARAM and STATE write nothing.
 * Caller: an alarm set before refers to the old time: set it again. */
/* Level: PARAM[F,r] STATE[F,r] HW[r] BUSY[r] */
SPL_Status RTC_SetDateTime(const RTC_DateTimeTypeDef *dateTime);

/* Reads calendar, time and weekday of one moment.
 * PARAM: dateTime is NULL.
 * STATE: the module clock is off (FULL); the RTC is not active, or runs in 12-hour format (other
 * firmware): RTC_SetDateTime.
 * BUSY: the second changed in three reads one after the other; call again.
 * HW: the registers hold no date.
 * State on failure: *dateTime is not changed.
 * Caller: none */
/* Level: PARAM[F] STATE[F,r] HW[r] BUSY[r] */
SPL_Status RTC_GetDateTime(RTC_DateTimeTypeDef *dateTime);

/* Sets the alarm and clears an old alarm event. The interrupt enable is not changed.
 * PARAM: alarm is NULL (FULL); repeat is not RTC_ALARM_*; a value does not exist; RTC_ALARM_ONCE
 * is not later than now, before or after it is written (then the alarm date is cleared; an alarm
 * that rang in that moment is OK and its flag stays; with the alarm interrupt on, the handler may
 * already have taken that flag: PARAM then does not mean the alarm was missed - count the alarm
 * in the handler). With a repetition the unused fields may have
 * any valid value.
 * STATE, BUSY: as RTC_GetDateTime; nothing written, the old alarm stays.
 * HW: the calendar holds no valid date (nothing written, the old alarm stays), or a date, a time or
 * a mask does not read back (the alarm date is cleared and never matches, unless the date registers
 * themselves take no value).
 * Caller: RTC_EnableInterrupts(RTC_EVENT_ALARM) or poll RTC_ReadFlags. After HW the new alarm is
 * not set and the old one may still come: RTC_DisableInterrupts(RTC_EVENT_ALARM), RTC_SetDateTime,
 * then this call again. */
/* Level: PARAM[F,r] STATE[F,r] HW[r] BUSY[r] */
SPL_Status RTC_SetAlarm(const RTC_DateTimeTypeDef *alarm, uint32_t repeat);

/* Sets the tick period and clears an old tick event.
 * PARAM: period is not RTC_TICK_*.
 * STATE: the module clock is off (FULL); the RTC is not active.
 * HW: the period does not read back.
 * Caller: the first tick may come early: the divider runs on. */
/* Level: PARAM[r] STATE[F,r] HW[r] */
SPL_Status RTC_SetTick(uint32_t period);

/* Enables the interrupt of these events, which also wakes the chip. The old flag of an event that
 * was not enabled yet is cleared first; a pending event that is already enabled stays. PARAM:
 * events is empty or not inside RTC_EVENTS_ALL.
 * STATE: the module clock is off.
 * HW: the enable does not read back.
 * Caller: RTC_IRQn in the NVIC. Not from an interrupt handler (read-modify-write). */
/* Level: PARAM[r] STATE[F] HW[r] */
SPL_Status RTC_EnableInterrupts(uint32_t events);

/* Disables the interrupt of these events; the flags stay.
 * PARAM: events is empty or not inside RTC_EVENTS_ALL.
 * STATE: the module clock is off.
 * HW: the enable does not read back.
 * Caller: not from an interrupt handler (read-modify-write). */
/* Level: PARAM[r] STATE[F] HW[r] */
SPL_Status RTC_DisableInterrupts(uint32_t events);

/* *events = RTC_EVENT_* bits that are set. No side effect.
 * PARAM: events is NULL.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[F] STATE[F] */
SPL_Status RTC_ReadFlags(uint32_t *events);

/* Clears event flags; others are not touched.
 * PARAM: events is empty or not inside RTC_EVENTS_ALL.
 * STATE: the module clock is off.
 * Caller: the flag register is in the RTC clock domain: in an interrupt handler clear first, then
 * work. */
/* Level: PARAM[r] STATE[F] */
SPL_Status RTC_ClearFlags(uint32_t events);

/* Compensates the source with its measured frequency in 1/64 Hz (32768 Hz = 2097152).
 * PARAM: frequency is outside RTC_FREQUENCY_MIN..MAX: no crystal of this RTC.
 * STATE: the module clock is off (FULL); the RTC is not active; the RTC runs from LIRC (the
 * compensation is defined for the 32 kHz crystal, TRM 6.16.5.8); nothing written.
 * BUSY: the last value is still being taken (up to 24 ms); nothing written.
 * HW: the compensation enable (CLKFMT.DCOMPEN) or the value does not read back; when the enable
 * does not, the value is not written.
 * Caller: measure with the 1 Hz or LXT clock output. Works within about 1 s. */
/* Level: PARAM[r] STATE[F,r] HW[r] BUSY[r] */
SPL_Status RTC_SetFrequency(uint32_t frequency);

/* Writes one spare register, kept over reset and on VBAT.
 * PARAM: index is above 19.
 * STATE: the module clock is off.
 * HW: the value does not read back.
 * Caller: a mass erase of the flash and a tamper event clear all of them. SPR5..SPR19 are M467
 * registers; on an M463 only index 0..4 exist (Q-017). */
/* Level: PARAM[r] STATE[F] HW[r] */
SPL_Status RTC_WriteSpare(uint32_t index, uint32_t value);

/* Reads one spare register.
 * PARAM: index is above 19; value is NULL (FULL).
 * STATE: the module clock is off.
 * HW: the access does not open (SPRCTL.SPRRWEN does not read back); value is not written; the
 * enable is written to 0 again.
 * Caller: 0 after the first power-up. */
/* Level: PARAM[F,r] STATE[F] HW[r] */
SPL_Status RTC_ReadSpare(uint32_t index, uint32_t *value);

#ifdef __cplusplus
}
#endif

#endif /* M460_RTC_H */
