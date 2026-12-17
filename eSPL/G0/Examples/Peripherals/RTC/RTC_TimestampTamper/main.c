/* SPDX-License-Identifier: MIT */
/* RTC_TimestampTamper: two security functions of the RTC domain, both polled.
 *   Timestamp: the user button B1 is on PC13 = RTC_TS; each press (falling edge) latches the
 *              calendar time with sub-second resolution in the timestamp registers.
 *   Tamper:    TAMP_IN2 on PA0, level detection, active low, internal pull-up. Pulling PA0 to
 *              GND is a tamper event: the hardware erases the backup registers at once. After the
 *              wire is removed the example writes the backup registers again.
 * The calendar is set to 12:00:00 at every start; the backup registers get the pattern
 * 0xA5A50000 + index.
 * Shows: RTC_TimestampConfig (WOULD_BLOCK from RTC_TimestampGet until a timestamp exists; the
 * year is not captured); TAMP_FilterConfig before an input is enabled (shared by all inputs):
 * 128 Hz sampling, 4 samples, pull-up precharge, so a short spike is no tamper; a level tamper
 * flag sets again while the input stays active, so it is cleared and checked one loop later.
 * ES0548 2.2.6: toggling PC13 can disturb the LSE crystal (no workaround); here PC13 is the
 * timestamp input by design, so a press may shift the calendar slightly. */
#include "ex_board.h"

#define LSE_DRIVE 1U
#define BKP_PATTERN 0xA5A50000UL
#define TAMP_INPUT 2U
#define TAMP_FREQ_128HZ 7U  /* TAMPFREQ = 111: RTCCLK / 256 */
#define TAMP_FILTER_4 2U    /* TAMPFLT = 10: 4 consecutive samples */
#define TAMP_PRECHARGE_1 0U /* TAMPPRCH = 00: 1 RTCCLK cycle */
#define SS_PREDIV 255U      /* RTC_SetPrescaler sync divider */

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
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_RTCAPB));
    EX_CHECK(PWR_SetBackupAccess(1U));
    EX_WAIT(RTC_LSEStart(LSE_DRIVE, 0U), 10U); /* BUSY: LSERDY still falling after LSEON = 0 */
    EX_WAIT_FLAG(RTC_LSEReady(&ready), ready, 3000U);
    EX_WAIT(RTC_ClockConfig(RTC_CLOCK_LSE), 10U);

    EX_CHECK(RTC_WriteProtectDisable());
    EX_WAIT(RTC_EnterInit(), 1100U);
    EX_WAIT_FLAG(RTC_InitReady(&ready), ready, 100U);
    EX_CHECK(RTC_SetPrescaler(127U, SS_PREDIV)); /* 32768 Hz -> 1 Hz */
    EX_CHECK(RTC_SetHourFormat(RTC_FORMAT_24H));
    EX_CHECK(RTC_SetTime(&time));
    EX_CHECK(RTC_SetDate(&date));
    EX_CHECK(RTC_ExitInit());
    /* Timestamp on the falling edge of RTC_TS (B1 pressed = low), no interrupt. */
    EX_CHECK(RTC_TimestampConfig(1U, 1U, 0U, 0U));
    EX_CHECK(RTC_WriteProtectEnable());
}

static void TamperInit(void)
{
    TAMP_InputTypeDef in;

    in.enable = 0U;
    in.active_high = 0U; /* tamper = PA0 low */
    in.no_erase = 0U;    /* erase the backup registers on the event */
    in.masked = 0U;
    in.irq = 0U; /* polled */
    /* TAMP survives a system reset: an earlier run left TAMP2E = 1, and TAMP_FilterConfig refuses
     * (STATE) while any external input is enabled. Disable the input first. */
    EX_CHECK(TAMP_InputConfig(TAMP_INPUT, &in));
    EX_CHECK(TAMP_FilterConfig(TAMP_FREQ_128HZ, TAMP_FILTER_4, TAMP_PRECHARGE_1, 0U));
    EX_CHECK(TAMP_ClearFlags(TAMP_SR_TAMP2F)); /* stale event of an earlier run */
    in.enable = 1U;
    EX_CHECK(TAMP_InputConfig(TAMP_INPUT, &in));
}

/* Writes the pattern; 1 when every register reads back. */
static uint8_t BackupFill(void)
{
    uint32_t i;
    uint8_t ok = 1U;

    for (i = 0U; i < RTC_BACKUP_NB; i++)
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
    for (i = 0U; i < RTC_BACKUP_NB; i++)
    {
        uint32_t value = 0U;

        EX_CHECK(RTC_BackupRead(i, &value));
        Ex_Print(" ");
        Ex_PrintHex(value);
    }
    Ex_Print("\r\n");
}

static void PollTimestamp(void)
{
    RTC_TimeTypeDef time;
    RTC_DateTypeDef date;
    uint32_t ss = 0U;
    uint8_t overflow = 0U;
    SPL_Status status = RTC_TimestampGet(&time, &date, &ss, &overflow);

    if (status == SPL_WOULD_BLOCK)
    {
        return; /* no press since the last read */
    }
    Ex_CheckLine(status, (uint32_t)__LINE__);
    Ex_Print("timestamp ");
    Print2(time.hours);
    Ex_Print(":");
    Print2(time.minutes);
    Ex_Print(":");
    Print2(time.seconds);
    Ex_Print(".");
    /* Sub-second counter counts down from SS_PREDIV: elapsed part = (PREDIV_S - SS) / 256 s. */
    Print3(((SS_PREDIV - (ss & SS_PREDIV)) * 1000U) / (SS_PREDIV + 1U));
    if (overflow != 0U)
    {
        Ex_Print(", OVERFLOW: presses lost");
    }
    Ex_Print("\r\n");
    Ex_LedToggle();
}

int main(void)
{
    uint8_t tampered = 0U;

    Ex_Init();
    Ex_Print("\r\nRTC_TimestampTamper: B1 = timestamp, PA0 to GND = tamper\r\n");
    RtcStart();
    TamperInit();
    Ex_Print(BackupFill() != 0U ? "backup registers written\r\n" : "backup write FAILED\r\n");
    BackupPrint();

    for (;;)
    {
        uint32_t flags = 0U;

        PollTimestamp();
        EX_CHECK(TAMP_GetFlags(&flags));
        if ((flags & TAMP_SR_TAMP2F) != 0U)
        {
            if (tampered == 0U)
            {
                tampered = 1U;
                Ex_Print("TAMPER on PA0: ");
                BackupPrint(); /* erased by the hardware */
                Ex_Print("remove the wire from PA0\r\n");
            }
            /* Level detection: the flag sets again within a few samples while PA0 stays low. */
            EX_CHECK(TAMP_ClearFlags(TAMP_SR_TAMP2F));
        }
        else if (tampered != 0U)
        {
            /* The flag stayed clear for one loop period (> 4 samples): input released. */
            tampered = 0U;
            Ex_Print(BackupFill() != 0U ? "tamper released, backup registers written again\r\n"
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
