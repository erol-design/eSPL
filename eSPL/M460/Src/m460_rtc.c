/* RTC driver, see Inc/m460_rtc.h and Docs/v0.1_RTC_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_rtc.h"
#include "m460_priv.h"

#define RTC_INIT_KEY 0xA5EB1357U
#define RTC_YEAR_FIRST 2000U
#define RTC_YEAR_LAST 2099U
#define RTC_READ_TRIES 3U
#define RTC_CAL_FIELDS 0x00FF1F3FU
#define RTC_TIME_FIELDS 0x003F7F7FU
#define RTC_FREQADJ_FIELDS (RTC_FREQADJ_INTEGER_Msk | RTC_FREQADJ_FRACTION_Msk)

static uint32_t RTC_ToBcd(uint32_t value)
{
    return ((value / 10U) << 4) | (value % 10U);
}

static uint32_t RTC_FromBcd(uint32_t bcd)
{
    return (((bcd >> 4) & 0xFU) * 10U) + (bcd & 0xFU);
}

static uint32_t RTC_DaysInMonth(uint32_t year, uint32_t month)
{
    uint32_t days = 31U;

    if (month == 2U)
    {
        days = ((year % 4U) == 0U) ? 29U : 28U; /* right for 2000..2099 */
    }
    else if ((month == 4U) || (month == 6U) || (month == 9U) || (month == 11U))
    {
        days = 30U;
    }
    else
    {
        days = 31U;
    }
    return days;
}

static uint32_t RTC_DateTimeValid(const RTC_DateTimeTypeDef *t)
{
    return ((t->year >= RTC_YEAR_FIRST) && (t->year <= RTC_YEAR_LAST) && (t->month >= 1U) &&
            (t->month <= 12U) && (t->day >= 1U) && (t->day <= RTC_DaysInMonth(t->year, t->month)) &&
            (t->hour <= 23U) && (t->minute <= 59U) && (t->second <= 59U))
               ? 1U
               : 0U;
}

/* 0 Sunday. 2000-01-01 was a Saturday. */
static uint32_t RTC_Weekday(const RTC_DateTimeTypeDef *t)
{
    uint32_t years = t->year - RTC_YEAR_FIRST;
    uint32_t days = (years * 365U) + ((years + 3U) / 4U) + (t->day - 1U);
    uint32_t month;

    for (month = 1U; month < t->month; month++)
    {
        days += RTC_DaysInMonth(t->year, month);
    }
    return (days + RTC_WEEKDAY_SATURDAY) % 7U;
}

static uint32_t RTC_CalendarBits(const RTC_DateTimeTypeDef *t)
{
    return (RTC_ToBcd(t->year - RTC_YEAR_FIRST) << RTC_CAL_YEAR_Pos) |
           (RTC_ToBcd(t->month) << RTC_CAL_MON_Pos) | RTC_ToBcd(t->day);
}

static uint32_t RTC_TimeBits(const RTC_DateTimeTypeDef *t)
{
    return (RTC_ToBcd(t->hour) << RTC_TIME_HR_Pos) | (RTC_ToBcd(t->minute) << RTC_TIME_MIN_Pos) |
           RTC_ToBcd(t->second);
}

static uint32_t RTC_Active(void)
{
    return RTC->INIT & RTC_INIT_ACTIVE_Msk;
}

SPL_Status RTC_Init(uint32_t source)
{
    uint32_t running;
    uint32_t control;

    SPL_REQUIRE((CLK->APBCLK0 & CLK_APBCLK0_RTCCKEN_Msk) != 0U, SPL_ERR_STATE);
    if (source > RTC_SOURCE_LIRC)
    {
        return SPL_ERR_PARAM; /* would run on another clock than the caller thinks */
    }
    running = (source == RTC_SOURCE_LXT) ? CLK_STATUS_LXTSTB_Msk : CLK_STATUS_LIRCSTB_Msk;
    if ((CLK->STATUS & running) == 0U)
    {
        return SPL_ERR_STATE; /* active RTC with a standing time */
    }
    control = RTC->LXTCTL & ~(RTC_LXTCTL_RTCCKSEL_Msk | RTC_LXTCTL_C32KSEL_Msk);
    control |= source << RTC_LXTCTL_RTCCKSEL_Pos;
    if (RTC->LXTCTL != control)
    {
        RTC->LXTCTL = control;
        if (RTC->LXTCTL != control)
        {
            return SPL_ERR_HW; /* source not taken */
        }
    }
    if (RTC_Active() == 0U)
    {
        RTC->INIT = RTC_INIT_KEY;
        if (RTC_Active() == 0U)
        {
            return SPL_BUSY; /* still in reset state */
        }
    }
    return SPL_OK;
}

SPL_Status RTC_SetDateTime(const RTC_DateTimeTypeDef *dateTime)
{
    uint32_t calendar;
    uint32_t time;
    uint32_t read;

    SPL_REQUIRE((CLK->APBCLK0 & CLK_APBCLK0_RTCCKEN_Msk) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(dateTime != NULL, SPL_ERR_PARAM);
    if (RTC_DateTimeValid(dateTime) == 0U)
    {
        return SPL_ERR_PARAM; /* the chip counts on from any digits */
    }
    if (RTC_Active() == 0U)
    {
        return SPL_ERR_STATE; /* the registers take nothing before RTC_Init */
    }
    calendar = RTC_CalendarBits(dateTime);
    time = RTC_TimeBits(dateTime);
    RTC->CLKFMT |= RTC_CLKFMT_24HEN_Msk;
    /* The old time could reach midnight between the two writes: time first, then the date. */
    RTC->TIME = time;
    RTC->CAL = calendar;
    RTC->WEEKDAY = RTC_Weekday(dateTime);
    /* CAL is read before TIME: a midnight after any write or read shows in the TIME read */
    read = RTC->CAL & RTC_CAL_FIELDS;
    if ((RTC->TIME & RTC_TIME_FIELDS) < time)
    {
        return SPL_BUSY; /* midnight passed during the call: the date may be one day behind */
    }
    if (read != calendar)
    {
        return SPL_ERR_HW; /* not taken */
    }
    return SPL_OK;
}

SPL_Status RTC_GetDateTime(RTC_DateTimeTypeDef *dateTime)
{
    RTC_DateTimeTypeDef now;
    uint32_t calendar;
    uint32_t time;
    uint32_t tries;

    SPL_REQUIRE((CLK->APBCLK0 & CLK_APBCLK0_RTCCKEN_Msk) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(dateTime != NULL, SPL_ERR_PARAM);
    if ((RTC_Active() == 0U) || ((RTC->CLKFMT & RTC_CLKFMT_24HEN_Msk) == 0U))
    {
        return SPL_ERR_STATE; /* standing, or hour digits with another meaning */
    }
    for (tries = 0U; tries < RTC_READ_TRIES; tries++)
    {
        time = RTC->TIME & RTC_TIME_FIELDS;
        calendar = RTC->CAL & RTC_CAL_FIELDS;
        now.weekday = RTC->WEEKDAY & RTC_WEEKDAY_WEEKDAY_Msk;
        if ((RTC->TIME & RTC_TIME_FIELDS) == time)
        {
            now.year = RTC_YEAR_FIRST + RTC_FromBcd(calendar >> RTC_CAL_YEAR_Pos);
            now.month = RTC_FromBcd((calendar >> RTC_CAL_MON_Pos) & 0x1FU);
            now.day = RTC_FromBcd(calendar & 0x3FU);
            now.hour = RTC_FromBcd((time >> RTC_TIME_HR_Pos) & 0x3FU);
            now.minute = RTC_FromBcd((time >> RTC_TIME_MIN_Pos) & 0x7FU);
            now.second = RTC_FromBcd(time & 0x7FU);
            if ((RTC_DateTimeValid(&now) == 0U) || (RTC_CalendarBits(&now) != calendar) ||
                (RTC_TimeBits(&now) != time) || (now.weekday > 6U))
            {
                return SPL_ERR_HW; /* digits that are no date, or no weekday */
            }
            *dateTime = now;
            return SPL_OK;
        }
    }
    return SPL_BUSY; /* time changed in every read */
}

SPL_Status RTC_SetAlarm(const RTC_DateTimeTypeDef *alarm, uint32_t repeat)
{
    static const uint8_t timeMask[4] = {0x00U, 0x00U, 0x30U, 0x3CU};
    RTC_DateTimeTypeDef now;
    uint32_t calendar;
    uint32_t calendarMask;
    uint32_t time;
    SPL_Status st;

    SPL_REQUIRE(alarm != NULL, SPL_ERR_PARAM);
    if ((repeat > RTC_ALARM_MINUTE) || (RTC_DateTimeValid(alarm) == 0U))
    {
        return SPL_ERR_PARAM; /* would never match */
    }
    st = RTC_GetDateTime(&now);
    if (st != SPL_OK)
    {
        return st;
    }
    calendar = RTC_CalendarBits(alarm);
    calendarMask = (repeat == RTC_ALARM_ONCE) ? 0U : 0x3FU;
    time = RTC_TimeBits(alarm);
    /* BCD fields from year to second compare like numbers. */
    if ((repeat == RTC_ALARM_ONCE) &&
        ((calendar < RTC_CalendarBits(&now)) ||
         ((calendar == RTC_CalendarBits(&now)) && (time <= RTC_TimeBits(&now)))))
    {
        return SPL_ERR_PARAM; /* in the past: would never come */
    }
    /* A date that never matches while the parts are written one after the other. */
    RTC->CALM = 0U;
    RTC->CAMSK = 0U;
    RTC->TALM = time;
    RTC->TAMSK = timeMask[repeat];
    RTC->INTSTS = RTC_EVENT_ALARM; /* write-1-to-clear: alarm of the old setting */
    RTC->CALM = calendar;
    RTC->CAMSK = calendarMask;
    if ((RTC->TALM != time) || (RTC->TAMSK != timeMask[repeat]) || (RTC->CALM != calendar) ||
        (RTC->CAMSK != calendarMask))
    {
        RTC->CALM = 0U; /* a date that never matches */
        RTC->CAMSK = 0U;
        return SPL_ERR_HW; /* alarm not taken */
    }
    if (repeat == RTC_ALARM_ONCE)
    {
        /* the clock may have passed the alarm second while it was written */
        st = RTC_GetDateTime(&now);
        if (st != SPL_OK)
        {
            return st; /* the alarm is set; whether it is still ahead is not known */
        }
        if (((RTC->INTSTS & RTC_EVENT_ALARM) == 0U) &&
            ((calendar < RTC_CalendarBits(&now)) ||
             ((calendar == RTC_CalendarBits(&now)) && (time <= RTC_TimeBits(&now)))))
        {
            /* missed: a date that never matches (CAMSK is 0 for a single alarm); a flag that
             * came stays */
            RTC->CALM = 0U;
            return SPL_ERR_PARAM;
        }
    }
    return SPL_OK;
}

SPL_Status RTC_SetTick(uint32_t period)
{
    SPL_REQUIRE((CLK->APBCLK0 & CLK_APBCLK0_RTCCKEN_Msk) != 0U, SPL_ERR_STATE);
    if (period > RTC_TICK_1_128_S)
    {
        return SPL_ERR_PARAM; /* would be another period */
    }
    if (RTC_Active() == 0U)
    {
        return SPL_ERR_STATE; /* the register takes nothing before RTC_Init */
    }
    RTC->TICK = period;
    RTC->INTSTS = RTC_EVENT_TICK; /* write-1-to-clear: tick of the old period */
    if (RTC->TICK != period)
    {
        return SPL_ERR_HW; /* period not taken */
    }
    return SPL_OK;
}

SPL_Status RTC_EnableInterrupts(uint32_t events)
{
    uint32_t fresh;

    SPL_REQUIRE((CLK->APBCLK0 & CLK_APBCLK0_RTCCKEN_Msk) != 0U, SPL_ERR_STATE);
    if ((events == 0U) || ((events & ~RTC_EVENTS_ALL) != 0U))
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    fresh = events & ~RTC->INTEN; /* the enables have the positions of the flags */
    if (fresh != 0U)
    {
        RTC->INTSTS = fresh; /* an event from before would interrupt at once */
        RTC->INTEN |= fresh;
    }
    if ((RTC->INTEN & events) != events)
    {
        return SPL_ERR_HW; /* not enabled */
    }
    return SPL_OK;
}

SPL_Status RTC_DisableInterrupts(uint32_t events)
{
    SPL_REQUIRE((CLK->APBCLK0 & CLK_APBCLK0_RTCCKEN_Msk) != 0U, SPL_ERR_STATE);
    if ((events == 0U) || ((events & ~RTC_EVENTS_ALL) != 0U))
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    RTC->INTEN &= ~events;
    if ((RTC->INTEN & events) != 0U)
    {
        return SPL_ERR_HW; /* still enabled */
    }
    return SPL_OK;
}

SPL_Status RTC_ReadFlags(uint32_t *events)
{
    SPL_REQUIRE((CLK->APBCLK0 & CLK_APBCLK0_RTCCKEN_Msk) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(events != NULL, SPL_ERR_PARAM);
    *events = RTC->INTSTS & RTC_EVENTS_ALL;
    return SPL_OK;
}

SPL_Status RTC_ClearFlags(uint32_t events)
{
    SPL_REQUIRE((CLK->APBCLK0 & CLK_APBCLK0_RTCCKEN_Msk) != 0U, SPL_ERR_STATE);
    if ((events == 0U) || ((events & ~RTC_EVENTS_ALL) != 0U))
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    RTC->INTSTS = events; /* write-1-to-clear: direct write */
    (void)RTC->INTSTS;    /* read-back: the clear has reached the register (METHOD 1.7) */
    return SPL_OK;
}

SPL_Status RTC_SetFrequency(uint32_t frequency)
{
    uint32_t value;

    SPL_REQUIRE((CLK->APBCLK0 & CLK_APBCLK0_RTCCKEN_Msk) != 0U, SPL_ERR_STATE);
    if ((frequency < RTC_FREQUENCY_MIN) || (frequency > RTC_FREQUENCY_MAX))
    {
        return SPL_ERR_PARAM; /* a wrong unit or a broken crystal, not a correction */
    }
    if (RTC_Active() == 0U)
    {
        return SPL_ERR_STATE; /* CLKFMT takes nothing before RTC_Init */
    }
    if ((RTC->LXTCTL & RTC_LXTCTL_RTCCKSEL_Msk) != 0U)
    {
        return SPL_ERR_STATE; /* LIRC: the compensation is for the 32 kHz crystal (CCL-2 rerun) */
    }
    if ((RTC->FREQADJ & RTC_FREQADJ_FCRBUSY_Msk) != 0U)
    {
        return SPL_BUSY; /* the last value is not taken yet */
    }
    value =
        (((frequency - RTC_FREQUENCY_MIN) / 64U) << RTC_FREQADJ_INTEGER_Pos) | (frequency % 64U);
    RTC->CLKFMT |= RTC_CLKFMT_DCOMPEN_Msk;
    if ((RTC->CLKFMT & RTC_CLKFMT_DCOMPEN_Msk) == 0U)
    {
        return SPL_ERR_HW; /* compensation not on: the value would have no effect */
    }
    RTC->FREQADJ = value;
    if ((RTC->FREQADJ & RTC_FREQADJ_FIELDS) != value)
    {
        return SPL_ERR_HW; /* value not taken */
    }
    return SPL_OK;
}

/* Access to the spare registers on / off; the clear flag is not touched. */
static void RTC_SpareAccess(uint32_t enable)
{
    uint32_t control = RTC->SPRCTL & ~(RTC_SPRCTL_SPRRWEN_Msk | RTC_SPRCTL_SPRCSTS_Msk);

    control |= enable;
    RTC->SPRCTL = control;
}

SPL_Status RTC_WriteSpare(uint32_t index, uint32_t value)
{
    uint32_t stored;

    SPL_REQUIRE((CLK->APBCLK0 & CLK_APBCLK0_RTCCKEN_Msk) != 0U, SPL_ERR_STATE);
    if (index >= RTC_SPARE_COUNT)
    {
        return SPL_ERR_PARAM; /* another RTC register */
    }
    RTC_SpareAccess(RTC_SPRCTL_SPRRWEN_Msk);
    RTC->SPR[index] = value;
    stored = RTC->SPR[index];
    RTC_SpareAccess(0U);
    if (stored != value)
    {
        return SPL_ERR_HW; /* not stored */
    }
    return SPL_OK;
}

SPL_Status RTC_ReadSpare(uint32_t index, uint32_t *value)
{
    SPL_REQUIRE((CLK->APBCLK0 & CLK_APBCLK0_RTCCKEN_Msk) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(value != NULL, SPL_ERR_PARAM);
    if (index >= RTC_SPARE_COUNT)
    {
        return SPL_ERR_PARAM; /* another RTC register */
    }
    RTC_SpareAccess(RTC_SPRCTL_SPRRWEN_Msk);
    if ((RTC->SPRCTL & RTC_SPRCTL_SPRRWEN_Msk) == 0U)
    {
        RTC_SpareAccess(0U); /* leave the access closed, as on success */
        return SPL_ERR_HW;   /* access not opened: the register would not give its value */
    }
    *value = RTC->SPR[index];
    RTC_SpareAccess(0U);
    return SPL_OK;
}
