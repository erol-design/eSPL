/* RTC driver, v0.5B slice 2 (Docs/v0.5_EXTI_RTC_CONTRACT.md). No static state. Classes (METHOD
 * 1.12): argument checks and the software-bit state checks (DBP, RTCAPBEN, BYPSHAD, ALRxE, WUTE,
 * prescaler rules) are SPL_REQUIRE (V, FULL only); hardware-set conditions (INITF, RSF, ALRxWF,
 * WUTWF, SHPF, RECALPF, stale event flags, tamper flags, read backs) are plain returns (R).
 * RTC_ISR is never written read-modify-write: ISR = (every rc_w0 bit 1 and the bits to clear 0)
 * | the INIT bit as read (rc_w0 bits written as 1 do nothing). The write protection (WPR) is
 * opened and closed around each write block. ADD1H / SUB1H of CR are write-only and always masked
 * out of a read-modify-write. */
#define SPL_LIBRARY_BUILD 1
#include "stm32h7_rtc.h"
#include <stddef.h>

#define RTC_ISR_KEEP 0x0002FF20U /* every rc_w0 bit of RTC_ISR */
#define RTC_FLAGS_ALL 0x0003FF7FU
#define RTC_FLAGS_CLEARABLE                                                                        \
    (RTC_FLAG_ALRAF | RTC_FLAG_ALRBF | RTC_FLAG_WUTF | RTC_FLAG_RSF | RTC_FLAG_TAMP1F |            \
     RTC_FLAG_TAMP2F | RTC_FLAG_TAMP3F)
#define RTC_TAMPF_ALL (RTC_FLAG_TAMP1F | RTC_FLAG_TAMP2F | RTC_FLAG_TAMP3F)
#define RTC_CR_WRONLY (RTC_CR_ADD1H | RTC_CR_SUB1H)
#define RTC_PRER_RESET 0x007F00FFU
#define RTC_SSR_OVF 0x8000U
#define RTC_OFF_BKP 0x50U
/* CCL-2 YAP-03: backup register offset and count must match the device header layout. */
_Static_assert(offsetof(RTC_TypeDef, BKP0R) == RTC_OFF_BKP, "RTC_OFF_BKP must match BKP0R");
_Static_assert(offsetof(RTC_TypeDef, BKP31R) == (RTC_OFF_BKP + (4U * (RTC_BKP_COUNT - 1U))),
               "RTC_BKP_COUNT must match the BKPxR registers of the device header");

/* Pure helpers (Tools/pure_checks.txt): constant arithmetic and plain register reads of PWR / RCC /
 * RTC (never SSR / TR / DR, which lock the shadow registers). */

static uint32_t Rtc_Dbp(void)
{
    return ((PWR->CR1 & PWR_CR1_DBP) != 0U) ? 1U : 0U;
}

static uint32_t Rtc_ApbOn(void)
{
    return ((RCC->APB4ENR & RCC_APB4ENR_RTCAPBEN) != 0U) ? 1U : 0U;
}

/* RTCCLK is present: RTCEN = 1 and the selected oscillator is switched on by software (LSE:
 * LSEON, LSI: LSION - LSIRDY alone can come from the IWDG -, HSE: HSEON). Ready bits are not
 * used: a starting oscillator is BUSY, an absent one is STATE. */
static uint32_t Rtc_ClockPresent(void)
{
    uint32_t bdcr = RCC->BDCR;
    uint32_t sel = (bdcr & RCC_BDCR_RTCSEL) >> RCC_BDCR_RTCSEL_Pos;
    uint32_t on = 0U;

    if ((bdcr & RCC_BDCR_RTCEN) == 0U)
    {
        return 0U;
    }
    if (sel == 1U)
    {
        on = bdcr & RCC_BDCR_LSEON;
    }
    else if (sel == 2U)
    {
        on = RCC->CSR & RCC_CSR_LSION;
    }
    else if (sel == 3U)
    {
        on = RCC->CR & RCC_CR_HSEON;
    }
    else
    {
        /* RTCSEL = 00: no clock */
    }
    return (on != 0U) ? 1U : 0U;
}

/* A flag that hardware raises by itself is not up: BUSY when the clock exists, STATE when it
 * does not (the flag would never rise). */
static SPL_Status Rtc_NotYet(void)
{
    return (Rtc_ClockPresent() == 0U) ? SPL_ERR_STATE : SPL_BUSY;
}

static uint32_t Rtc_IsLeap(uint32_t yy)
{
    return ((yy % 4U) == 0U) ? 1U : 0U;
}

static uint32_t Rtc_DaysIn(uint32_t yy, uint32_t month)
{
    uint32_t d = 31U;

    if ((month == 4U) || (month == 6U) || (month == 9U) || (month == 11U))
    {
        d = 30U;
    }
    else if (month == 2U)
    {
        d = (Rtc_IsLeap(yy) != 0U) ? 29U : 28U;
    }
    else
    {
        /* 31 */
    }
    return d;
}

/* RTC weekday code (1 Monday .. 7 Sunday), Sakamoto's rule; the year is 2000 + yy. */
static uint32_t Rtc_Weekday(uint32_t yy, uint32_t month, uint32_t day)
{
    static const uint32_t t[12] = {0U, 3U, 2U, 5U, 0U, 3U, 5U, 1U, 4U, 6U, 2U, 4U};
    uint32_t y = 2000U + yy - ((month < 3U) ? 1U : 0U);
    uint32_t w = (y + (y / 4U) - (y / 100U) + (y / 400U) + t[(month - 1U) % 12U] + day) % 7U;

    return (w == 0U) ? 7U : w;
}

static uint32_t Rtc_Bcd(uint32_t v)
{
    return ((v / 10U) << 4U) | (v % 10U);
}

/* Decoded value of a two digit BCD field; 0xFF when a digit is above 9. */
static uint32_t Rtc_Unbcd(uint32_t tens, uint32_t units)
{
    return ((tens > 9U) || (units > 9U)) ? 0xFFU : ((tens * 10U) + units);
}

/* Hours of a time of day in the given format are valid. */
static uint32_t Rtc_HoursOk(uint32_t fmt12, uint32_t hours, uint32_t pm)
{
    if (fmt12 != 0U)
    {
        return (((hours >= 1U) && (hours <= 12U)) && (pm <= 1U)) ? 1U : 0U;
    }
    return ((hours <= 23U) && (pm == 0U)) ? 1U : 0U;
}

static uint32_t Rtc_CalendarOk(const RTC_CalendarConfig_t *c)
{
    uint32_t ok = 1U;

    if ((c->hour_format > 1U) || (Rtc_HoursOk(c->hour_format, c->hours, c->pm) == 0U) ||
        (c->minutes > 59U) || (c->seconds > 59U) || (c->year > 99U) || (c->month < 1U) ||
        (c->month > 12U) || (c->async_div > 127U) || (c->sync_div > 32767U))
    {
        ok = 0U;
    }
    else if ((c->day < 1U) || (c->day > Rtc_DaysIn(c->year, c->month)))
    {
        ok = 0U;
    }
    else
    {
        /* valid */
    }
    return ok;
}

static uint32_t Rtc_AlarmOk(const RTC_AlarmConfig_t *a, uint32_t fmt12)
{
    uint32_t dmax = (a->weekday_sel != 0U) ? 7U : 31U;

    return (((a->weekday_sel <= 1U) && (a->day >= 1U) && (a->day <= dmax) && (a->minutes <= 59U) &&
             (a->seconds <= 59U) && (Rtc_HoursOk(fmt12, a->hours, a->pm) != 0U) &&
             ((a->field_mask & ~0xFU) == 0U) && (a->subsecond_bits <= 15U)))
               ? 1U
               : 0U;
}

/* The bits of the sub-second value that are compared. */
static uint32_t Rtc_SsMask(uint32_t bits)
{
    return (bits >= 15U) ? 0x7FFFU : ((1U << bits) - 1U);
}

static volatile uint32_t *Rtc_Bkp(uint32_t index)
{
    return (volatile uint32_t *)((uintptr_t)RTC_BASE + RTC_OFF_BKP + (4U * index));
}

/* Write protection: the two keys open it, one wrong key closes it (RM 46.3.8). */
static void Rtc_Unlock(void)
{
    RTC->WPR = 0xCAU;
    RTC->WPR = 0x53U;
}

static void Rtc_Lock(void)
{
    RTC->WPR = 0xFFU;
}

/* Leaves the initialization mode and closes the protection (every exit of RTC_SetCalendar). The
 * read of ISR (before the protection closes) shows whether INIT was cleared. */
static uint32_t Rtc_ExitInit(void)
{
    uint32_t chk;

    Rtc_Unlock();
    RTC->ISR = RTC_ISR_KEEP;
    chk = RTC->ISR;
    Rtc_Lock();
    return ((chk & RTC_ISR_INIT) == 0U) ? 1U : 0U;
}

static uint32_t Rtc_CrWrite(uint32_t clear, uint32_t set)
{
    uint32_t cr = (RTC->CR & ~(clear | RTC_CR_WRONLY)) | set;

    Rtc_Unlock();
    RTC->CR = cr;
    Rtc_Lock();
    return cr;
}

SPL_Status RTC_SetCalendar(const RTC_CalendarConfig_t *cfg, uint32_t budget)
{
    uint32_t isr;
    uint32_t n;
    uint32_t ready = 0U;
    uint32_t fmt;
    uint32_t prer;
    uint32_t tr;
    uint32_t dr;
    uint32_t cr;
    uint32_t bad;

    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(budget >= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(Rtc_CalendarOk(cfg) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Rtc_Dbp() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Rtc_ApbOn() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE((RTC->CR & RTC_CR_BYPSHAD) == 0U, SPL_ERR_STATE); /* ES0392 2.18.3 */
    prer = ((uint32_t)cfg->async_div << 16U) | (uint32_t)cfg->sync_div;
    SPL_REQUIRE(!(((RTC->CR & RTC_CR_REFCKON) != 0U) && (prer != 0x007F00FFU)), SPL_ERR_STATE);
    SPL_REQUIRE(!(((RTC->CR & (RTC_CR_ALRAE | RTC_CR_ALRBE | RTC_CR_WUTE)) != 0U) &&
                  (prer != (RTC->PRER & (RTC_PRER_PREDIV_A | RTC_PRER_PREDIV_S)))),
                SPL_ERR_STATE);
    isr = RTC->ISR;
    /* INIT = 0 needs a valid shadow set first (ES0392 2.18.3); INIT = 1 is a session that an
     * earlier failed call left open: it is carried on */
    if (((isr & RTC_ISR_INIT) == 0U) && ((isr & RTC_ISR_RSF) == 0U))
    {
        return Rtc_NotYet();
    }
    fmt = (cfg->hour_format != 0U) ? RTC_CR_FMT : 0U;
    tr = ((uint32_t)cfg->pm << 22U) | (Rtc_Bcd(cfg->hours) << 16U) | (Rtc_Bcd(cfg->minutes) << 8U) |
         Rtc_Bcd(cfg->seconds);
    dr = (Rtc_Bcd(cfg->year) << 16U) | (Rtc_Weekday(cfg->year, cfg->month, cfg->day) << 13U) |
         (Rtc_Bcd(cfg->month) << 8U) | Rtc_Bcd(cfg->day);

    /* window 1: INIT = 1, then the protection is closed for the wait */
    Rtc_Unlock();
    RTC->ISR = RTC_ISR_KEEP | RTC_ISR_INIT;
    Rtc_Lock();
    for (n = 0U; n < budget; n++)
    {
        if ((RTC->ISR & RTC_ISR_INITF) != 0U)
        {
            ready = 1U;
            break;
        }
    }
    if (ready == 0U)
    {
        if (Rtc_ExitInit() == 0U)
        {
            return SPL_ERR_HW;
        }
        return SPL_ERR_TIMEOUT;
    }
    /* window 2: prescaler (two stores, as RM0433 46.6.5 requires: PREDIV_S first, then PREDIV_A | PREDIV_S; the calendar is stopped
     * in INIT mode, so the first store with PREDIV_A = 0 never reaches a running clock tree), format, time, date */
    Rtc_Unlock();
    RTC->PRER = (uint32_t)cfg->sync_div;
    RTC->PRER = prer;
    cr = (RTC->CR & ~(RTC_CR_FMT | RTC_CR_WRONLY)) | fmt;
    RTC->CR = cr;
    RTC->TR = tr;
    RTC->DR = dr;
    /* HW-148 (measured on H753 rev V): with INIT = 1 and BYPSHAD = 0, TR / DR read the shadow set
     * (the old time), not the value just stored, so only PRER and FMT are verified here */
    bad = 0U;
    if ((RTC->PRER != prer) || ((RTC->CR & RTC_CR_FMT) != fmt))
    {
        bad = 1U;
    }
    RTC->ISR = RTC_ISR_KEEP; /* INIT = 0 */
    isr = RTC->ISR;
    Rtc_Lock();
    if ((bad != 0U) || ((isr & RTC_ISR_INIT) != 0U))
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

/* One (SSR, TR, DR) set, in this order: SSR / TR lock the shadow registers, DR releases them. */
static void Rtc_ReadSet(uint32_t *s)
{
    s[0] = RTC->SSR;
    s[1] = RTC->TR;
    s[2] = RTC->DR;
}

static uint32_t Rtc_SameSet(const uint32_t *a, const uint32_t *b)
{
    return ((a[0] == b[0]) && (a[1] == b[1]) && (a[2] == b[2])) ? 1U : 0U;
}

SPL_Status RTC_GetDateTime(RTC_DateTime *dt)
{
    uint32_t isr;
    uint32_t cr;
    uint32_t a[3];
    uint32_t b[3];
    uint32_t c[3];
    uint32_t *use = a;
    uint32_t fmt12;
    uint32_t ssr;
    uint32_t tr;
    uint32_t dr;
    uint32_t pm;
    uint32_t h;
    uint32_t mi;
    uint32_t sec;
    uint32_t yy;
    uint32_t mo;
    uint32_t d;
    uint32_t wd;

    SPL_REQUIRE(dt != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Rtc_ApbOn() != 0U, SPL_ERR_STATE);
    isr = RTC->ISR;
    if ((isr & (RTC_ISR_INITF | RTC_ISR_INIT)) != 0U)
    {
        return SPL_ERR_STATE; /* the calendar is stopped and RSF stays 0 */
    }
    cr = RTC->CR;
    if ((cr & RTC_CR_BYPSHAD) == 0U)
    {
        if ((isr & RTC_ISR_RSF) == 0U)
        {
            return Rtc_NotYet();
        }
        Rtc_ReadSet(a);
    }
    else
    {
        Rtc_ReadSet(a);
        Rtc_ReadSet(b);
        if (Rtc_SameSet(a, b) == 0U)
        {
            Rtc_ReadSet(c);
            if (Rtc_SameSet(b, c) == 0U)
            {
                return SPL_BUSY;
            }
            use = b;
        }
    }
    ssr = use[0];
    tr = use[1];
    dr = use[2];
    fmt12 = ((cr & RTC_CR_FMT) != 0U) ? 1U : 0U;
    pm = (tr >> 22U) & 1U;
    h = Rtc_Unbcd((tr >> 20U) & 3U, (tr >> 16U) & 15U);
    mi = Rtc_Unbcd((tr >> 12U) & 7U, (tr >> 8U) & 15U);
    sec = Rtc_Unbcd((tr >> 4U) & 7U, tr & 15U);
    yy = Rtc_Unbcd((dr >> 20U) & 15U, (dr >> 16U) & 15U);
    mo = Rtc_Unbcd((dr >> 12U) & 1U, (dr >> 8U) & 15U);
    d = Rtc_Unbcd((dr >> 4U) & 3U, dr & 15U);
    wd = (dr >> 13U) & 7U;
    if ((yy == 0xFFU) || (mi > 59U) || (sec > 59U) || (mo < 1U) || (mo > 12U) || (d < 1U) ||
        (d > 31U) || (wd < 1U) || (wd > 7U) ||
        (((fmt12 != 0U) && ((h < 1U) || (h > 12U))) || ((fmt12 == 0U) && (h > 23U))))
    {
        return SPL_ERR_HW;
    }
    dt->year = yy;
    dt->month = mo;
    dt->day = d;
    dt->weekday = wd;
    dt->hour_format = fmt12;
    dt->pm = pm;
    dt->hours = h;
    dt->minutes = mi;
    dt->seconds = sec;
    dt->subsecond = (ssr & 0xFFFFU);
    dt->sync_div = (RTC->PRER & RTC_PRER_PREDIV_S);
    return SPL_OK;
}

SPL_Status RTC_SetBypassShadow(uint8_t enable)
{
    SPL_REQUIRE(enable <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(Rtc_Dbp() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Rtc_ApbOn() != 0U, SPL_ERR_STATE);
    (void)Rtc_CrWrite(RTC_CR_BYPSHAD, (enable != 0U) ? RTC_CR_BYPSHAD : 0U);
    return SPL_OK;
}

SPL_Status RTC_GetFlags(uint32_t *flags)
{
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Rtc_ApbOn() != 0U, SPL_ERR_STATE);
    *flags = RTC->ISR & RTC_FLAGS_ALL;
    return SPL_OK;
}

SPL_Status RTC_ClearFlags(uint32_t flags)
{
    uint32_t isr;

    SPL_REQUIRE((flags != 0U) && ((flags & ~RTC_FLAGS_CLEARABLE) == 0U), SPL_ERR_PARAM);
    SPL_REQUIRE(Rtc_Dbp() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Rtc_ApbOn() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(!(((flags & RTC_FLAG_RSF) != 0U) && ((RTC->CR & RTC_CR_BYPSHAD) != 0U)),
                SPL_ERR_STATE);
    if ((flags & RTC_FLAG_RSF) != 0U)
    {
        Rtc_Unlock(); /* RSF is in the protected part of ISR */
    }
    isr = RTC->ISR;
    RTC->ISR = (RTC_ISR_KEEP & ~flags) | (isr & RTC_ISR_INIT);
    (void)RTC->ISR; /* METHOD 1.7: the clear has reached the peripheral before return */
    if ((flags & RTC_FLAG_RSF) != 0U)
    {
        Rtc_Lock();
    }
    return SPL_OK;
}

static volatile uint32_t *Rtc_AlrReg(uint32_t which)
{
    return (which == 0U) ? &RTC->ALRMAR : &RTC->ALRMBR;
}

static volatile uint32_t *Rtc_AlrSsReg(uint32_t which)
{
    return (which == 0U) ? &RTC->ALRMASSR : &RTC->ALRMBSSR;
}

static uint32_t Rtc_AlrE(uint32_t which)
{
    return (which == 0U) ? RTC_CR_ALRAE : RTC_CR_ALRBE;
}

static uint32_t Rtc_AlrIE(uint32_t which)
{
    return (which == 0U) ? RTC_CR_ALRAIE : RTC_CR_ALRBIE;
}

static uint32_t Rtc_AlrWF(uint32_t which)
{
    return (which == 0U) ? RTC_ISR_ALRAWF : RTC_ISR_ALRBWF;
}

static uint32_t Rtc_AlrF(uint32_t which)
{
    return (which == 0U) ? RTC_ISR_ALRAF : RTC_ISR_ALRBF;
}

SPL_Status RTC_AlarmConfig(RTC_Alarm which, const RTC_AlarmConfig_t *cfg)
{
    uint32_t w = (uint32_t)which;
    uint32_t cr;
    uint32_t prer;
    uint32_t smask;
    uint32_t reg;
    uint32_t ss;

    SPL_REQUIRE(w <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    cr = RTC->CR;
    SPL_REQUIRE(Rtc_AlarmOk(cfg, ((cr & RTC_CR_FMT) != 0U) ? 1U : 0U) != 0U, SPL_ERR_PARAM);
    smask = Rtc_SsMask(cfg->subsecond_bits);
    SPL_REQUIRE((((uint32_t)cfg->subsecond & ~smask) == 0U), SPL_ERR_PARAM);
    SPL_REQUIRE(Rtc_Dbp() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Rtc_ApbOn() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE((cr & Rtc_AlrE(w)) == 0U, SPL_ERR_STATE);
    prer = RTC->PRER & RTC_PRER_PREDIV_S;
    SPL_REQUIRE(!(((cfg->field_mask & RTC_ALARM_MASK_SECONDS) == 0U) && (prer < 3U)),
                SPL_ERR_STATE);
    SPL_REQUIRE(!((cfg->subsecond_bits != 0U) && ((uint32_t)cfg->subsecond > prer)), SPL_ERR_STATE);
    if ((RTC->ISR & Rtc_AlrWF(w)) == 0U)
    {
        return Rtc_NotYet();
    }
    reg = (((cfg->field_mask & RTC_ALARM_MASK_DATE) != 0U) ? RTC_ALRMAR_MSK4 : 0U) |
          (((uint32_t)cfg->weekday_sel != 0U) ? RTC_ALRMAR_WDSEL : 0U) | (Rtc_Bcd(cfg->day) << 24U) |
          ((uint32_t)cfg->pm << 22U) |
          (((cfg->field_mask & RTC_ALARM_MASK_HOURS) != 0U) ? RTC_ALRMAR_MSK3 : 0U) |
          (Rtc_Bcd(cfg->hours) << 16U) |
          (((cfg->field_mask & RTC_ALARM_MASK_MINUTES) != 0U) ? RTC_ALRMAR_MSK2 : 0U) |
          (Rtc_Bcd(cfg->minutes) << 8U) |
          (((cfg->field_mask & RTC_ALARM_MASK_SECONDS) != 0U) ? RTC_ALRMAR_MSK1 : 0U) |
          Rtc_Bcd(cfg->seconds);
    ss = ((uint32_t)cfg->subsecond_bits << 24U) | (uint32_t)cfg->subsecond;
    Rtc_Unlock();
    *Rtc_AlrReg(w) = reg;
    *Rtc_AlrSsReg(w) = ss;
    Rtc_Lock();
    return SPL_OK;
}

SPL_Status RTC_EnableAlarm(RTC_Alarm which, uint8_t interrupt)
{
    uint32_t w = (uint32_t)which;

    SPL_REQUIRE(w <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(interrupt <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(Rtc_Dbp() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Rtc_ApbOn() != 0U, SPL_ERR_STATE);
    if ((RTC->ISR & Rtc_AlrF(w)) != 0U)
    {
        return SPL_ERR_STATE; /* a stale event: it would raise the interrupt at once */
    }
    (void)Rtc_CrWrite(Rtc_AlrE(w) | Rtc_AlrIE(w),
                      Rtc_AlrE(w) | ((interrupt != 0U) ? Rtc_AlrIE(w) : 0U));
    return SPL_OK;
}

SPL_Status RTC_DisableAlarm(RTC_Alarm which)
{
    uint32_t w = (uint32_t)which;

    SPL_REQUIRE(w <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(Rtc_Dbp() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Rtc_ApbOn() != 0U, SPL_ERR_STATE);
    (void)Rtc_CrWrite(Rtc_AlrE(w) | Rtc_AlrIE(w), 0U);
    return SPL_OK;
}

SPL_Status RTC_WakeupConfig(RTC_WakeupClock clock, uint32_t reload)
{
    uint32_t c = (uint32_t)clock;
    uint32_t cr;

    SPL_REQUIRE((c <= 4U) || (c == 6U), SPL_ERR_PARAM);
    SPL_REQUIRE(reload <= 0xFFFFU, SPL_ERR_PARAM);
    SPL_REQUIRE(!((c == 3U) && (reload == 0U)), SPL_ERR_PARAM);
    SPL_REQUIRE(Rtc_Dbp() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Rtc_ApbOn() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE((RTC->CR & RTC_CR_WUTE) == 0U, SPL_ERR_STATE);
    if ((RTC->ISR & RTC_ISR_WUTWF) == 0U)
    {
        return Rtc_NotYet();
    }
    cr = (RTC->CR & ~(RTC_CR_WUCKSEL | RTC_CR_WRONLY)) | c;
    Rtc_Unlock();
    RTC->WUTR = reload;
    RTC->CR = cr;
    Rtc_Lock();
    return SPL_OK;
}

SPL_Status RTC_EnableWakeup(uint8_t interrupt)
{
    SPL_REQUIRE(interrupt <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(Rtc_Dbp() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Rtc_ApbOn() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE((RTC->CR & RTC_CR_WUTE) == 0U, SPL_ERR_STATE);
    if ((RTC->ISR & RTC_ISR_WUTWF) == 0U)
    {
        return Rtc_NotYet();
    }
    if ((RTC->ISR & RTC_ISR_WUTF) != 0U)
    {
        return SPL_ERR_STATE;
    }
    (void)Rtc_CrWrite(RTC_CR_WUTE | RTC_CR_WUTIE,
                      RTC_CR_WUTE | ((interrupt != 0U) ? RTC_CR_WUTIE : 0U));
    return SPL_OK;
}

SPL_Status RTC_DisableWakeup(void)
{
    SPL_REQUIRE(Rtc_Dbp() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Rtc_ApbOn() != 0U, SPL_ERR_STATE);
    (void)Rtc_CrWrite(RTC_CR_WUTE | RTC_CR_WUTIE, 0U);
    return SPL_OK;
}

SPL_Status RTC_CalibrationConfig(uint8_t add_512, uint32_t minus_pulses, RTC_CalPeriod period)
{
    uint32_t p = (uint32_t)period;
    uint32_t isr;

    SPL_REQUIRE(add_512 <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(minus_pulses <= 511U, SPL_ERR_PARAM);
    SPL_REQUIRE(p <= 2U, SPL_ERR_PARAM);
    SPL_REQUIRE(!((p == 1U) && ((minus_pulses & 1U) != 0U)), SPL_ERR_PARAM);
    SPL_REQUIRE(!((p == 2U) && ((minus_pulses & 3U) != 0U)), SPL_ERR_PARAM);
    SPL_REQUIRE(Rtc_Dbp() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Rtc_ApbOn() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(!((add_512 != 0U) && (((RTC->PRER & RTC_PRER_PREDIV_A) >> 16U) < 3U)),
                SPL_ERR_STATE);
    isr = RTC->ISR;
    if ((isr & (RTC_ISR_INITF | RTC_ISR_INIT)) != 0U)
    {
        return SPL_ERR_STATE;
    }
    if ((isr & RTC_ISR_RECALPF) != 0U)
    {
        return SPL_BUSY;
    }
    Rtc_Unlock();
    RTC->CALR = ((add_512 != 0U) ? RTC_CALR_CALP : 0U) | ((p == 1U) ? RTC_CALR_CALW16 : 0U) |
                ((p == 2U) ? RTC_CALR_CALW8 : 0U) | minus_pulses;
    Rtc_Lock();
    return SPL_OK;
}

SPL_Status RTC_StartShift(uint8_t add_second, uint32_t subtract_fs)
{
    uint32_t isr;
    uint32_t prer;
    uint32_t bypass;
    uint32_t ssr;

    SPL_REQUIRE(add_second <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE((add_second != 0U) || (subtract_fs != 0U), SPL_ERR_PARAM);
    prer = RTC->PRER & RTC_PRER_PREDIV_S;
    SPL_REQUIRE(subtract_fs <= prer, SPL_ERR_PARAM);
    SPL_REQUIRE(Rtc_Dbp() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Rtc_ApbOn() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE((RTC->CR & RTC_CR_REFCKON) == 0U, SPL_ERR_STATE);
    isr = RTC->ISR;
    if ((isr & (RTC_ISR_INITF | RTC_ISR_INIT)) != 0U)
    {
        return SPL_ERR_STATE;
    }
    if ((isr & RTC_ISR_SHPF) != 0U)
    {
        return SPL_BUSY;
    }
    bypass = RTC->CR & RTC_CR_BYPSHAD;
    if ((bypass == 0U) && ((isr & RTC_ISR_RSF) == 0U))
    {
        return Rtc_NotYet();
    }
    ssr = RTC->SSR;
    if (bypass == 0U)
    {
        (void)RTC->DR; /* the SSR read locked the shadow registers: DR releases them */
    }
    if ((ssr & RTC_SSR_OVF) != 0U)
    {
        return SPL_BUSY;
    }
    Rtc_Unlock();
    RTC->SHIFTR = ((add_second != 0U) ? RTC_SHIFTR_ADD1S : 0U) | subtract_fs;
    Rtc_Lock();
    return SPL_OK;
}

SPL_Status RTC_PollShift(void)
{
    SPL_REQUIRE(Rtc_ApbOn() != 0U, SPL_ERR_STATE);
    if ((RTC->ISR & RTC_ISR_SHPF) != 0U)
    {
        return SPL_BUSY;
    }
    return SPL_OK;
}

SPL_Status RTC_WriteBackup(uint32_t index, uint32_t value)
{
    SPL_REQUIRE(index < RTC_BKP_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(Rtc_Dbp() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Rtc_ApbOn() != 0U, SPL_ERR_STATE);
    if ((RTC->ISR & RTC_TAMPF_ALL) != 0U)
    {
        return SPL_ERR_STATE; /* the registers are held at zero while a tamper flag is set */
    }
    *Rtc_Bkp(index) = value;
    if (*Rtc_Bkp(index) != value)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status RTC_ReadBackup(uint32_t index, uint32_t *value)
{
    SPL_REQUIRE(index < RTC_BKP_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(value != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Rtc_ApbOn() != 0U, SPL_ERR_STATE);
    *value = *Rtc_Bkp(index);
    return SPL_OK;
}

SPL_Status RTC_GetControl(uint32_t *cr, uint32_t *tampcr, uint32_t *option)
{
    SPL_REQUIRE((cr != NULL) && (tampcr != NULL) && (option != NULL), SPL_ERR_PARAM);
    SPL_REQUIRE(Rtc_ApbOn() != 0U, SPL_ERR_STATE);
    *cr = RTC->CR;
    *tampcr = RTC->TAMPCR;
    *option = RTC->OR;
    return SPL_OK;
}
