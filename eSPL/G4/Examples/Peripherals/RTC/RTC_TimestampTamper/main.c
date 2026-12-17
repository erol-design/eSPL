/* SPDX-License-Identifier: MIT */
/* RTC_TimestampTamper: a tamper input that erases the backup registers and time-stamps the event.
 *   Tamper:    TAMP_IN2 on PA0, level detection, active low, internal pull-up precharge, filter
 *              4 samples at 128 Hz. Pulling PA0 to GND is a tamper event: the hardware erases
 *              the backup registers at once.
 *   Timestamp: RTC_CR.TAMPTS = 1 latches the calendar time (with sub-second resolution) at the
 *              tamper event, so the log says when the case was opened.
 * After the wire is removed the example writes the backup registers again. Both functions are
 * polled. The calendar is set to 2026-01-01 12:00:00 at every start; the backup registers get the
 * pattern 0xA5A50000 + index.
 *
 * Pin choice: the RTC_TS input (timestamp pin) and TAMP_IN1 are on PC13, which is also the B1
 * button and must stay static while the LSE crystal runs (ES0431 2.2.8, no workaround). This
 * example therefore keeps the PC13 timestamp off (RTC_TimestampConfig with enable = 0) and takes
 * the timestamp from the tamper event on PA0 instead. The TAMP function takes PA0 when TAMP2E is
 * set; no GPIO_Init is needed.
 *
 * Numbers: TAMPFREQ 7 = RTCCLK / 256 = 128 Hz sampling, TAMPFLT 2 = 4 consecutive low samples
 * (31 ms) before an event, so a short spike is no tamper; TAMPPRCH 0 = 1 RTCCLK cycle (30.5 us)
 * pull-up precharge before each sample. Sub-seconds: SS counts PREDIV_S 255 -> 0 in each second,
 * elapsed part = (255 - SS) / 256 s.
 *
 * Shows: TAMP_InputConfig with enable = 0 before TAMP_FilterConfig (TAMP keeps TAMP2E across a
 * system reset and FLTCR is refused while an input is enabled), stale TAMP flags cleared before
 * the input is armed, RTC_TimestampGet returning WOULD_BLOCK until a timestamp exists (the year
 * is not captured) and reporting overflow (TSOVF), a level tamper flag that sets again while the
 * input stays active (cleared and checked one loop later, further events counted, not hidden).
 * Driver gap: TAMPTS has no API (stm32g4_rtc.h: "set outside this API"); it is written directly
 * in RTC_CR with the RTC unlocked, keeping the ADD1H / SUB1H command bits 0.
 * ERRATA ES0431 2.10.3: with TAMPTS a tamper event can be lost for 4 APB cycles + 2 ck_apre
 * cycles after TSF is cleared (RTC_TimestampGet clears it): the TAMP2F flag, checked separately,
 * is the security signal, the timestamp is the log. ES0431 2.10.5 (LSE failure with TAMPTS) is
 * not covered here: a product monitors the LSE CSS. */
#include "ex_board.h"

#define LSE_DRIVE 0U /* LSEDRV low; same value in all examples of the series */
#define BKP_PATTERN 0xA5A50000UL
#define BKP_SHOWN 4U        /* registers printed (all RTC_BKP_COUNT are written / checked) */
#define TAMP_INPUT 2U       /* TAMP_IN2 = PA0 */
#define TAMP_FREQ_128HZ 7U  /* TAMPFREQ = 111: RTCCLK / 256 */
#define TAMP_FILTER_4 2U    /* TAMPFLT = 10: 4 consecutive samples, level detection */
#define TAMP_PRECHARGE_1 0U /* TAMPPRCH = 00: 1 RTCCLK cycle */
#define PREDIV_S 255U

static void Print2(uint32_t v)
{
    if (v < 10U)
    {
        Ex_Print("0");
    }
    Ex_PrintU32(v);
}

static void Print3(uint32_t v)
{
    if (v < 100U)
    {
        Ex_Print("0");
    }
    Print2(v);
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
    EX_CHECK(RTC_SetPrescaler(127U, PREDIV_S)); /* 32768 Hz -> 1 Hz */
    EX_CHECK(RTC_SetHourFormat(RTC_FORMAT_24H));
    EX_CHECK(RTC_SetTime(&time));
    EX_CHECK(RTC_SetDate(&date));
    EX_CHECK(RTC_ExitInit());
    /* No timestamp from the RTC_TS pin PC13 (see the header): TSE = 0, no interrupt. */
    EX_CHECK(RTC_TimestampConfig(0U, 0U, 0U, 0U));
    /* Direct register write, no driver API: timestamp on tamper event. TAMPTS works with
     * TSE = 0 (RM0440 RTC_CR). ADD1H / SUB1H are commands: never written back as 1. */
    RTC->CR = (RTC->CR & ~(RTC_CR_ADD1H | RTC_CR_SUB1H)) | RTC_CR_TAMPTS;
    EX_CHECK(RTC_WriteProtectEnable());
}

static void TamperInit(void)
{
    TAMP_InputTypeDef in;
    RTC_TimeTypeDef time;
    RTC_DateTypeDef date;
    uint32_t ss = 0U;
    uint8_t overflow = 0U;
    SPL_Status st;

    in.enable = 0U;
    in.active_high = 0U; /* tamper = PA0 low (level mode, TAMPFLT != 0) */
    in.no_erase = 0U;    /* erase the backup registers on the event */
    in.masked = 0U;
    in.irq = 0U; /* polled */
    /* TAMP survives a system reset: an earlier run left TAMP2E = 1, and TAMP_FilterConfig refuses
     * (STATE) while any external input is enabled. Disable the input first. */
    EX_CHECK(TAMP_InputConfig(TAMP_INPUT, &in));
    EX_CHECK(TAMP_FilterConfig(TAMP_FREQ_128HZ, TAMP_FILTER_4, TAMP_PRECHARGE_1, 0U));
    EX_CHECK(TAMP_ClearFlags(TAMP_SR_TAMP2F)); /* stale event of an earlier run */
    /* A timestamp left from an earlier run would be reported as a new event: read it once. */
    st = RTC_TimestampGet(&time, &date, &ss, &overflow);
    if ((st != SPL_OK) && (st != SPL_WOULD_BLOCK))
    {
        Ex_Fatal(st, (uint32_t)__LINE__);
    }
    in.enable = 1U;
    EX_CHECK(TAMP_InputConfig(TAMP_INPUT, &in));
}

/* Writes the pattern into every backup register; 1 when every register reads back. */
static uint8_t BackupFill(void)
{
    uint32_t i;
    uint8_t ok = 1U;

    for (i = 0U; i < RTC_BKP_COUNT; i++)
    {
        uint32_t value = 0U;

        EX_CHECK(RTC_BackupWrite(i, BKP_PATTERN + i));
        EX_CHECK(RTC_BackupRead(i, &value));
        if (value != (BKP_PATTERN + i))
        {
            ok = 0U;
        }
    }
    return ok;
}

static void BackupPrint(void)
{
    uint32_t i;

    Ex_Print("backup:");
    for (i = 0U; i < BKP_SHOWN; i++)
    {
        uint32_t value = 0U;

        EX_CHECK(RTC_BackupRead(i, &value));
        Ex_Print(" ");
        Ex_PrintHex(value);
    }
    Ex_Print(" ...\r\n");
}

/* 1 when a timestamp was read; printed only when print = 1. */
static uint8_t PollTimestamp(uint8_t print)
{
    RTC_TimeTypeDef time;
    RTC_DateTypeDef date;
    uint32_t ss = 0U;
    uint8_t overflow = 0U;
    SPL_Status status = RTC_TimestampGet(&time, &date, &ss, &overflow);

    if (status == SPL_WOULD_BLOCK)
    {
        return 0U; /* no event since the last read */
    }
    Ex_CheckLine(status, (uint32_t)__LINE__);
    if (print != 0U)
    {
        Ex_Print("  timestamp ");
        Print2(date.month);
        Ex_Print("-");
        Print2(date.day);
        Ex_Print(" ");
        Print2(time.hours);
        Ex_Print(":");
        Print2(time.minutes);
        Ex_Print(":");
        Print2(time.seconds);
        Ex_Print(".");
        Print3(((PREDIV_S - (ss & PREDIV_S)) * 1000U) / (PREDIV_S + 1U));
        if (overflow != 0U)
        {
            Ex_Print(", OVERFLOW: events lost");
        }
        Ex_Print("\r\n");
    }
    return 1U;
}

int main(void)
{
    uint8_t tampered = 0U;
    uint32_t repeats = 0U;

    Ex_Init();
    Ex_Print("\r\nRTC_TimestampTamper: PA0 to GND = tamper (erase + timestamp)\r\n");
    RtcStart();
    TamperInit();
    Ex_Print((BackupFill() != 0U) ? "backup registers written\r\n" : "backup write FAILED\r\n");
    BackupPrint();

    for (;;)
    {
        uint32_t flags = 0U;

        EX_CHECK(TAMP_GetFlags(&flags));
        if ((flags & TAMP_SR_TAMP2F) != 0U)
        {
            if (tampered == 0U)
            {
                tampered = 1U;
                repeats = 0U;
                Ex_Print("TAMPER on PA0\r\n");
                if (PollTimestamp(1U) == 0U)
                {
                    Ex_Print("  no timestamp (lost, ES0431 2.10.3)\r\n");
                }
                Ex_Print("  ");
                BackupPrint(); /* erased by the hardware */
                Ex_Print("remove the wire from PA0\r\n");
                Ex_LedToggle();
            }
            else
            {
                repeats += PollTimestamp(0U); /* level still active: counted */
            }
            /* Level detection: the flag sets again within a few samples while PA0 stays low. */
            EX_CHECK(TAMP_ClearFlags(TAMP_SR_TAMP2F));
        }
        else if (tampered != 0U)
        {
            /* The flag stayed clear for one loop period (> 4 samples): input released. */
            tampered = 0U;
            repeats += PollTimestamp(0U);
            Ex_Print("tamper released (");
            Ex_PrintU32(repeats);
            Ex_Print(" further events while held)\r\n");
            Ex_Print((BackupFill() != 0U) ? "backup registers written again\r\n"
                                          : "backup write FAILED\r\n");
            BackupPrint();
        }
        else
        {
            /* nothing to do */
        }
        Ex_DelayMs(100U);
    }
}
