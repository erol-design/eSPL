/* Real-time clock RTC driver, v0.5B slice 2 (Docs/v0.5_EXTI_RTC_CONTRACT.md, RM0433 Rev 9 section
 * 46, ES0392 2.2.32 / 2.2.33 / 2.18.x). The calendar, two alarms, the wake-up timer, the
 * calibration, the shift and the 32 backup registers. Not covered: time stamp, tamper, the
 * outputs (RTC_CALIB / RTC_ALARM), RTC_OR (RTC_GetControl only reads them). No static state. The
 * only wait is the INITF poll of RTC_SetCalendar, bounded by the caller's budget. 32 bit accesses.
 * The write protection (RTC_WPR) is opened for a short block and closed again in every API that
 * needs it: no API that uses it may be called from an interrupt (the others are marked ISR-safe).
 * The caller owns: DBP (PWR_SetBackupAccess), the clock source (RCC_SetRtcClockSource) and its
 * oscillator, the EXTI line and the NVIC.
 */
#ifndef STM32H7_RTC_H
#define STM32H7_RTC_H

#include <stddef.h>
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define RTC_FORMAT_24H 0U
#define RTC_FORMAT_12H 1U
#define RTC_BKP_COUNT 32U

/* Flags (the bit positions of RTC_ISR). Status flags are read-only; event flags are cleared by
 * RTC_ClearFlags (only the ones listed there). */
#define RTC_FLAG_ALRAWF 0x00000001U
#define RTC_FLAG_ALRBWF 0x00000002U
#define RTC_FLAG_WUTWF 0x00000004U
#define RTC_FLAG_SHPF 0x00000008U
#define RTC_FLAG_INITS 0x00000010U
#define RTC_FLAG_RSF 0x00000020U
#define RTC_FLAG_INITF 0x00000040U
#define RTC_FLAG_ALRAF 0x00000100U
#define RTC_FLAG_ALRBF 0x00000200U
#define RTC_FLAG_WUTF 0x00000400U
#define RTC_FLAG_TSF 0x00000800U
#define RTC_FLAG_TSOVF 0x00001000U
#define RTC_FLAG_TAMP1F 0x00002000U
#define RTC_FLAG_TAMP2F 0x00004000U
#define RTC_FLAG_TAMP3F 0x00008000U
#define RTC_FLAG_RECALPF 0x00010000U
#define RTC_FLAG_ITSF 0x00020000U

/* Alarm field mask bits (1 = the field is ignored). */
#define RTC_ALARM_MASK_SECONDS 0x1U
#define RTC_ALARM_MASK_MINUTES 0x2U
#define RTC_ALARM_MASK_HOURS 0x4U
#define RTC_ALARM_MASK_DATE 0x8U

typedef struct
{
    uint32_t hour_format; /* RTC_FORMAT_24H / RTC_FORMAT_12H */
    uint32_t pm;          /* 12 hour format only */
    uint32_t hours;       /* 0..23, or 1..12 in the 12 hour format */
    uint32_t minutes;
    uint32_t seconds;
    uint32_t year; /* 0..99 = 2000..2099 */
    uint32_t month;
    uint32_t day;
    uint32_t async_div; /* PREDIV_A 0..127 */
    uint32_t sync_div;  /* PREDIV_S 0..32767 */
} RTC_CalendarConfig_t;

typedef struct
{
    uint32_t year;
    uint32_t month;
    uint32_t day;
    uint32_t weekday; /* 1 Monday .. 7 Sunday */
    uint32_t hour_format;
    uint32_t pm;
    uint32_t hours;
    uint32_t minutes;
    uint32_t seconds;
    uint32_t subsecond; /* RTC_SSR, raw */
    uint32_t sync_div;  /* PREDIV_S: the fraction is (sync_div - subsecond) / (sync_div + 1) */
} RTC_DateTime;

typedef enum
{
    RTC_ALARM_A = 0,
    RTC_ALARM_B = 1
} RTC_Alarm;

typedef struct
{
    uint32_t hours;
    uint32_t minutes;
    uint32_t seconds;
    uint32_t pm;
    uint32_t day;            /* a date 1..31, or a weekday 1..7 with weekday_sel = 1 */
    uint32_t weekday_sel;    /* 0: date, 1: weekday */
    uint32_t field_mask;     /* OR of RTC_ALARM_MASK_*: the fields that are ignored */
    uint32_t subsecond_bits; /* MASKSS: 0 = no sub-second compare, 1..15 = low SS bits compared */
    uint32_t subsecond;      /* SS[14:0] */
} RTC_AlarmConfig_t;

typedef enum
{
    RTC_WUCLK_RTCCLK_DIV16 = 0,
    RTC_WUCLK_RTCCLK_DIV8 = 1,
    RTC_WUCLK_RTCCLK_DIV4 = 2,
    RTC_WUCLK_RTCCLK_DIV2 = 3,
    RTC_WUCLK_SPRE = 4,
    RTC_WUCLK_SPRE_PLUS_2P16 = 6
} RTC_WakeupClock;

typedef enum
{
    RTC_CAL_PERIOD_32S = 0,
    RTC_CAL_PERIOD_16S = 1,
    RTC_CAL_PERIOD_8S = 2
} RTC_CalPeriod;

/* RTC-1. One initialization session: INIT is set (write window 1), INITF is polled with the
 * protection closed (at most budget reads of RTC_ISR; the first read after the window is read 1),
 * then PRER (two stores), CR.FMT, TR and DR are written (window 2), read back, INIT is cleared and
 * the protection is closed. The weekday is computed. budget is in RTC_ISR reads; a safe value is
 * about 2 * (4 * f_cpu / f_rtcclk) / 6 (about 19500 at 480 MHz and 32768 Hz). PARAM: cfg NULL,
 * budget 0, a field out of range, a date that does not exist. STATE: DBP = 0, RTCAPBEN = 0,
 * BYPSHAD = 1 (RTC_SetBypassShadow(0) first), REFCKON = 1 with a prescaler other than
 * 127 / 255, an alarm or the wake-up timer enabled while the prescaler would change. BUSY or
 * STATE: INIT = 0 and RSF = 0 (the clock is absent: STATE). TIMEOUT: INITF not seen in budget
 * reads (INIT cleared, protection closed, nothing written). HW: a read back differs or INIT stays
 * set; the calendar may run with new partial values or be stopped: call again, then
 * RCC_ResetBackupDomain. Entering with INIT = 1 (an earlier failed session) skips the RSF gate.
 * The calendar stops during the call. Caller: the RTC vectors masked meanwhile (an ISR that clears
 * a flag can undo INIT), the prescaler giving 1 Hz, fPCLK >= 7 fRTCCLK or BYPSHAD = 1; year 2000
 * is not told from "not set" by INITS (keep a signature in a backup register). Thread only. */
/* Level: PARAM[F] STATE[F,r] HW[r] TIMEOUT[r] BUSY[r] */
SPL_Status RTC_SetCalendar(const RTC_CalendarConfig_t *cfg, uint32_t budget);
/* RTC-2. Reads SSR, TR, DR in that order (DR last: it releases the shadow lock). BYPSHAD = 0: one
 * set; BYPSHAD = 1: two sets, a third when they differ, BUSY if the third differs from the
 * second. Written only on OK. PARAM: dt NULL. STATE: RTCAPBEN = 0, init mode (INITF or INIT), the
 * clock absent with RSF = 0. BUSY: RSF = 0 (BYPSHAD = 0) with a clock present, or no stable set.
 * HW: a BCD digit above 9 or a field out of range (the backup domain reset was missed, ES0392
 * 2.2.32 / 2.2.33). A dead LSE freezes the time and still returns OK: watch RCC_GetOscReady.
 * After a shift or RTC_SetCalendar, BUSY until RSF. Thread only; never from an interrupt. */
/* Level: PARAM[F] STATE[F,r] HW[r] BUSY[r] */
SPL_Status RTC_GetDateTime(RTC_DateTime *dt);
/* RTC-3. CR.BYPSHAD = enable (ADD1H / SUB1H masked). 0 to 1 clears RSF; 1 to 0 raises RSF after
 * about one RTCCLK. PARAM: enable above 1. STATE: DBP = 0, RTCAPBEN = 0. Caller: enable = 1 when
 * fPCLK < 7 fRTCCLK. */
/* Level: PARAM[F] STATE[F] */
SPL_Status RTC_SetBypassShadow(uint8_t enable);
/* RTC-4. *flags = RTC_ISR & the RTC_FLAG_* set (INIT is not a flag). No side effect, ISR-safe.
 * PARAM: NULL. STATE: RTCAPBEN = 0. */
/* Level: PARAM[F] STATE[F] */
SPL_Status RTC_GetFlags(uint32_t *flags);
/* RTC-5. Clears the flags of the set: ALRAF, ALRBF, WUTF, RSF, TAMP1F, TAMP2F, TAMP3F (TSF, TSOVF,
 * ITSF and the status flags are PARAM). ISR = (every rc_w0 bit 1 and the asked ones 0) | the INIT
 * bit as read; ISR is read back (a 1 that remains is not an error: the clear takes two APB
 * cycles). Clearing TAMPxF erases a diagnostic: read it first. PARAM: empty set or other bits.
 * STATE: DBP = 0, RTCAPBEN = 0, RSF with BYPSHAD = 1. RSF is protected by the write protection:
 * that path opens it and is not for an ISR. ISR-safe for the other flags, but not while
 * RTC_SetCalendar runs. */
/* Level: PARAM[F] STATE[F] */
SPL_Status RTC_ClearFlags(uint32_t flags);
/* RTC-6. ALRMxR and ALRMxSSR (BCD, masks, weekday select, MASKSS, SS); the alarm is not enabled.
 * Hours are checked against the current CR.FMT (a masked field is range checked, not used).
 * PARAM: which above 1, NULL, a field out of range, field_mask above 15, subsecond_bits above 15,
 * subsecond above 0x7FFF or with bits outside the compared ones. STATE: DBP = 0, RTCAPBEN = 0,
 * the alarm enabled (RTC_DisableAlarm first), the seconds compared with PREDIV_S < 3, a compared
 * sub-second value above PREDIV_S (the counter never shows it). STATE or BUSY: ALRxWF = 0 (about 2
 * RTCCLK after the disable; the clock absent: STATE). Caller: EXTI line 17 and the NVIC; a fixed
 * date in the past never fires; with sub-seconds, a halted core re-raises ALRxF (ES0392 2.18.4). */
/* Level: PARAM[F] STATE[F,r] BUSY[r] */
SPL_Status RTC_AlarmConfig(RTC_Alarm which, const RTC_AlarmConfig_t *cfg);
/* RTC-7. CR: ALRxE (and ALRxIE = interrupt). Already enabled: the interrupt enable is updated.
 * PARAM: which above 1, interrupt above 1. STATE: DBP = 0, RTCAPBEN = 0, a stale ALRxF (clear it
 * first). */
/* Level: PARAM[F] STATE[F,r] */
SPL_Status RTC_EnableAlarm(RTC_Alarm which, uint8_t interrupt);
/* RTC-8. CR: ALRxE and ALRxIE cleared. ALRxF is not cleared. PARAM: which above 1. STATE: DBP = 0,
 * RTCAPBEN = 0. ALRxWF rises after about 2 RTCCLK: an RTC_AlarmConfig right after is BUSY. */
/* Level: PARAM[F] STATE[F] */
SPL_Status RTC_DisableAlarm(RTC_Alarm which);
/* RTC-9. WUTR = reload, CR.WUCKSEL = clock; the timer is not started. PARAM: clock not in the
 * enum, reload above 0xFFFF, DIV2 with reload 0 (forbidden). STATE: DBP = 0, RTCAPBEN = 0, WUTE =
 * 1. STATE or BUSY: WUTWF = 0. Caller: EXTI line 19 and RTC_WKUP_IRQn; only LSE or LSI wakes from
 * Stop / Standby. */
/* Level: PARAM[F] STATE[F,r] BUSY[r] */
SPL_Status RTC_WakeupConfig(RTC_WakeupClock clock, uint32_t reload);
/* RTC-10. CR: WUTE (and WUTIE = interrupt). PARAM: interrupt above 1. STATE: DBP = 0, RTCAPBEN =
 * 0, WUTE = 1 already (RTC_DisableWakeup first), a stale WUTF. STATE or BUSY: WUTWF = 0. */
/* Level: PARAM[F] STATE[F,r] BUSY[r] */
SPL_Status RTC_EnableWakeup(uint8_t interrupt);
/* RTC-11. CR: WUTE and WUTIE cleared. WUTF is not cleared. STATE: DBP = 0, RTCAPBEN = 0. */
/* Level: STATE[F] */
SPL_Status RTC_DisableWakeup(void);
/* RTC-12. CALR = CALP (add_512), CALW16 / CALW8 (period), CALM (minus_pulses); written directly,
 * not read back (CALR is blocked for about three ck_apre: RECALPF). PARAM: add_512 above 1,
 * minus_pulses above 511, period not in the enum, a bit stuck at 0 asked: bit 0 with 16 s, bits 1:0
 * with 8 s. STATE: DBP = 0, RTCAPBEN = 0, add_512 with PREDIV_A < 3, init mode (INITF or INIT).
 * BUSY: RECALPF = 1. Caller: the correction value from a measured clock. */
/* Level: PARAM[F] STATE[F,r] BUSY[r] */
SPL_Status RTC_CalibrationConfig(uint8_t add_512, uint32_t minus_pulses, RTC_CalPeriod period);
/* RTC-13. SHIFTR = ADD1S | SUBFS (a direct store): the clock is delayed by subtract_fs /
 * (PREDIV_S + 1) s, and add_second advances it by one second. PARAM: add_second above 1,
 * subtract_fs above 0x7FFF or above PREDIV_S, both zero. STATE: DBP = 0, RTCAPBEN = 0, REFCKON =
 * 1, init mode, the clock absent with RSF = 0. BUSY: SHPF = 1, RSF = 0 (BYPSHAD = 0), SSR[15] = 1
 * (a previous shift overflowed). With BYPSHAD = 0 the SSR read is followed by a DR read that
 * releases the shadow lock. Poll RTC_PollShift; RTC_GetDateTime is BUSY until RSF. */
/* Level: PARAM[F] STATE[F,r] BUSY[r] */
SPL_Status RTC_StartShift(uint8_t add_second, uint32_t subtract_fs);
/* RTC-14. BUSY while SHPF = 1, OK when done. STATE: RTCAPBEN = 0. ISR-safe. */
/* Level: STATE[F] BUSY[r] */
SPL_Status RTC_PollShift(void);
/* RTC-15. BKPxR = value, read back. No write protection is involved, DBP is enough. PARAM: index
 * above 31. STATE: DBP = 0, RTCAPBEN = 0, TAMP1F / TAMP2F / TAMP3F set (the registers are held at
 * zero while a tamper flag is set: read the flags, RTC_ClearFlags, write again; if the flag comes
 * back the tamper source is still active). HW: the read back differs (written, not kept). */
/* Level: PARAM[F] STATE[F,r] HW[r] */
SPL_Status RTC_WriteBackup(uint32_t index, uint32_t value);
/* RTC-16. *value = BKPxR, written only on OK. PARAM: index above 31, value NULL. STATE: RTCAPBEN =
 * 0. ISR-safe. */
/* Level: PARAM[F] STATE[F] */
SPL_Status RTC_ReadBackup(uint32_t index, uint32_t *value);
/* RTC-17. Raw RTC_CR, RTC_TAMPCR and RTC_OR (what an earlier firmware left in the backup domain:
 * OSEL, COE, TSE, REFCKON, the tamper setup). Nothing is written. PARAM: a NULL pointer. STATE:
 * RTCAPBEN = 0. Outputs only on OK. ISR-safe. */
/* Level: PARAM[F] STATE[F] */
SPL_Status RTC_GetControl(uint32_t *cr, uint32_t *tampcr, uint32_t *option);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_RTC_H */
