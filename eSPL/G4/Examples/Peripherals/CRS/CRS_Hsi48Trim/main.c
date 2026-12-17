/* SPDX-License-Identifier: MIT */
/* CRS_Hsi48Trim: the clock recovery system measures the HSI48 oscillator against the 32.768 kHz
 * LSE crystal and trims it automatically.
 *  1. Manual trim (TRIM 64, AUTOTRIMEN = 0): the frequency error captured at one SYNC event is
 *     printed (FECAP counts, FEDIR direction).
 *  2. Automatic trim: the CRS adjusts TRIM until the error is below 3 x FELIM (SYNCOK); then
 *     TRIM and the error are printed once per second.
 *
 * SYNC = LSE 32768 Hz, SYNCDIV /1: RELOAD = 48 MHz / 32768 Hz - 1 = 1463 (CRS_CalcReload), so the
 * CRS counts 1464 HSI48 cycles per SYNC period (30.5 us). 48 MHz is not an integer multiple of
 * 32768 Hz: the trimmed HSI48 settles at 1464 x 32768 Hz = 47.972 MHz (-0.057 %); with USB SOF
 * (1 kHz) as SYNC the target is exact. FELIM = ceil(1464 x 0.18 % / 2) = 2 counts
 * (CRS_CalcErrorLimit; HSI48 trim step 0.11 % typ / 0.18 % max, DS12288 Table 44 - RM0440 8.4.6
 * says to take the step from the datasheet: the maximum step keeps one trim step inside the
 * +-FELIM band, so the automatic trim does not hunt). RELOAD > 128 x FELIM holds (1463 > 256).
 * SYNCOKF / SYNCWARNF / an error flag are set at every SYNC event; ESYNCF is not usable as a
 * "measurement done" flag: it is set only when the counter reaches zero, which never happens while
 * HSI48 runs slower than the target (the SYNC reloads the counter first).
 *
 * Shows: the caller duties of the CRS driver (CRS APB clock, HSI48 started and ready, SYNC source
 * running: LSE needs backup-domain access PWR DBP = 1), CRS_Config only with CEN = 0 (CFGR is
 * write-protected while the counter runs), the sticky flags cleared before a fresh result is
 * trusted, the first SYNC after CEN = 1 only starting the counter, CRS_TrySyncOk polled with a
 * bound (a missing SYNC is not visible in any register), error flags reported and the example
 * stopped, never cleared silently. The LSE drive level is the same in every example of the series
 * (RTC_LSEStart refuses another one while the LSE runs). ES0431 2.2.8: PC13 (B1) is not used,
 * it stays static while the LSE runs. */
#include "ex_board.h"

#define TARGET_HZ RCC_HSI48_HZ
#define SYNC_HZ RCC_LSE_HZ
#define TRIM_STEP_CENTI_PCT 18U /* HSI48 trim step max 0.18 % (DS12288 Table 44) */
#define SYNC_TIMEOUT_MS 100U
#define LSE_DRIVE 0U /* LSEDRV low; same value in all examples of the series */

static uint32_t g_reload;

/* error counts -> 0.01 % units, printed as x.xx % */
static void PrintError(const CRS_StatusTypeDef *st)
{
    uint32_t centi = (st->fecap * 10000U) / (g_reload + 1U);

    Ex_Print("TRIM ");
    Ex_PrintU32(st->trim);
    Ex_Print(", error ");
    Ex_PrintU32(st->fecap);
    Ex_Print(" counts = ");
    Ex_PrintU32(centi / 100U);
    Ex_Print(".");
    if ((centi % 100U) < 10U)
    {
        Ex_Print("0");
    }
    Ex_PrintU32(centi % 100U);
    Ex_Print((st->fedir != 0U) ? " % (HSI48 slow)\r\n" : " % (HSI48 fast)\r\n");
}

/* An error flag ends the example visibly (no silent clear). */
static void CheckCrs(SPL_Status status, const CRS_StatusTypeDef *st, uint32_t line)
{
    if (status == SPL_ERR_HW)
    {
        Ex_Print("CRS error flags ");
        Ex_PrintHex(st->flags);
        Ex_Print("\r\n");
    }
    Ex_CheckLine(status, line);
}

static void ConfigCrs(uint32_t auto_trim)
{
    CRS_InitTypeDef init;
    uint32_t felim = 0U;

    EX_CHECK(CRS_Disable()); /* CFGR is write-protected while CEN = 1 */
    EX_CHECK(CRS_CalcReload(TARGET_HZ, SYNC_HZ, &g_reload));
    EX_CHECK(CRS_CalcErrorLimit(TARGET_HZ, SYNC_HZ, TRIM_STEP_CENTI_PCT, &felim));
    init.sync_source = CRS_SYNCSRC_LSE;
    init.sync_divider = 0U; /* /1 */
    init.sync_polarity = 0U;
    init.reload = g_reload;
    init.error_limit = felim;
    init.trim = CRS_TRIM_DEFAULT;
    init.auto_trim = auto_trim;
    EX_CHECK(CRS_Config(&init));
    EX_CHECK(CRS_ClearFlags(CRS_CLEAR_ALL)); /* sticky flags of an earlier configuration */
    EX_CHECK(CRS_Enable());
}

/* Bounded wait for SYNCOK; error flags stop the example. */
static uint32_t WaitSyncOk(CRS_StatusTypeDef *st)
{
    uint32_t t0 = Ex_Millis();
    SPL_Status status = CRS_TrySyncOk(st);

    while (status == SPL_WOULD_BLOCK)
    {
        if (Ex_Expired(t0, SYNC_TIMEOUT_MS) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__); /* no SYNC: LSE stopped? */
        }
        status = CRS_TrySyncOk(st);
    }
    CheckCrs(status, st, (uint32_t)__LINE__);
    return Ex_Millis() - t0;
}

static void ManualMeasure(void)
{
    CRS_StatusTypeDef st;
    SPL_Status status;
    uint32_t t0;
    uint32_t round;

    ConfigCrs(0U);
    /* Every evaluated SYNC event sets SYNCOKF or SYNCWARNF (or an error flag, fatal in
     * CheckCrs). ESYNCF would not do: it never sets while HSI48 is slow. The first SYNC after
     * CEN = 1 only starts the counter: wait for one event, clear, and use the next capture. */
    for (round = 0U; round < 2U; round++)
    {
        EX_CHECK(CRS_ClearFlags(CRS_ICR_SYNCOKC | CRS_ICR_SYNCWARNC));
        t0 = Ex_Millis();
        do
        {
            status = CRS_GetStatus(&st);
            CheckCrs(status, &st, (uint32_t)__LINE__);
            if (Ex_Expired(t0, SYNC_TIMEOUT_MS) != 0U)
            {
                Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__); /* no SYNC: LSE not running? */
            }
        } while ((st.flags & (CRS_ISR_SYNCOKF | CRS_ISR_SYNCWARNF)) == 0U);
    }
    Ex_Print("manual : ");
    PrintError(&st);
}

int main(void)
{
    CRS_StatusTypeDef st;
    uint8_t ready = 0U;
    uint32_t ms;

    Ex_Init();
    Ex_Print("\r\nCRS_Hsi48Trim: HSI48 trimmed against LSE\r\n");

    /* LSE: RCC_BDCR is in the backup domain, writable only with DBP = 1. */
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_PWR));
    EX_CHECK(PWR_SetBackupAccess(1U));
    EX_WAIT(RTC_LSEStart(LSE_DRIVE, 0U), 10U);        /* BUSY: LSERDY still falling */
    EX_WAIT_FLAG(RTC_LSEReady(&ready), ready, 5000U); /* crystal start-up up to ~2 s */
    EX_CHECK(RCC_StartOsc(RCC_OSC_HSI48));
    EX_WAIT_FLAG(RCC_GetOscReady(RCC_OSC_HSI48, &ready), ready, 10U);
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_CRS));

    ManualMeasure();

    ConfigCrs(1U);
    ms = WaitSyncOk(&st);
    Ex_Print("auto   : SYNCOK after ");
    Ex_PrintU32(ms);
    Ex_Print(" ms\r\n");

    for (;;)
    {
        Ex_DelayMs(1000U);
        /* Flags are sticky: clear, then wait for the next SYNCOK. */
        EX_CHECK(CRS_ClearFlags(CRS_ICR_SYNCOKC | CRS_ICR_SYNCWARNC | CRS_ICR_ESYNCC));
        (void)WaitSyncOk(&st);
        Ex_Print("auto   : ");
        PrintError(&st);
        Ex_LedToggle();
    }
}
