/* SPDX-License-Identifier: MIT */
/* CRS_Hsi48Trim: the clock recovery system measures the HSI48 oscillator against the 32.768 kHz
 * LSE crystal and trims it automatically.
 *  1. Manual trim (factory TRIM 64, AUTOTRIMEN = 0): the frequency error captured at one SYNC
 *     event is printed (FECAP counts, FEDIR direction).
 *  2. Automatic trim: the CRS adjusts TRIM until the error is below FELIM (SYNCOK); then TRIM and
 *     the error are printed once per second.
 *
 * SYNC = LSE 32768 Hz, SYNCDIV /1: RELOAD = 48 MHz / 32768 Hz - 1 = 1463 (CRS_CalcReload), so the
 * CRS counts 1464 HSI48 cycles per SYNC period. 48 MHz is not an integer multiple of 32768 Hz:
 * the trimmed HSI48 settles at 1464 x 32768 Hz = 47.97 MHz (-0.057 %); with USB SOF (1 kHz) as
 * SYNC the target is exact. FELIM = ceil(1464 x 0.18 % / 2) = 2 counts (CRS_CalcErrorLimit, trim
 * step 0.11 % typ / 0.18 % max, DS13560 Table 45: the maximum step keeps one trim step inside
 * the +-FELIM band, so the automatic trim does not hunt).
 *
 * Shows: the caller duties of the CRS driver (CRS APB clock, HSI48 started and ready, SYNC source
 * running: LSE needs backup-domain access PWR DBP = 1), CRS_Config only with CEN = 0, stale flags
 * cleared before a result is trusted, CRS_TrySyncOk polled with a bound (a missing SYNC is not
 * visible in any register), error flags reported, never cleared silently.
 * Only G0B1 / G0C1 have the CRS (SPL_G0_HAS_CRS); other SKUs print that they need one. ES0548
 * 2.2.6: keep PC13 (B1) still while the LSE runs; this example does not use the button. */
#include "ex_board.h"

#if SPL_G0_HAS_CRS

#define SYNC_HZ RCC_LSE_HZ
#define TRIM_STEP_CENTI_PCT 18U /* HSI48 trim step max 0.18 % (DS13560 Table 45) */
#define SYNC_TIMEOUT_MS 100U
#define LSE_DRIVE 1U /* LSEDRV medium-low */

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
    EX_CHECK(CRS_CalcReload(48000000UL, SYNC_HZ, &g_reload));
    EX_CHECK(CRS_CalcErrorLimit(48000000UL, SYNC_HZ, TRIM_STEP_CENTI_PCT, &felim));
    init.sync_source = CRS_SYNCSRC_LSE;
    init.sync_divider = 0U;
    init.sync_polarity = 0U;
    init.reload = g_reload;
    init.error_limit = felim;
    init.trim = CRS_TRIM_DEFAULT;
    init.auto_trim = auto_trim;
    EX_CHECK(CRS_Config(&init));
    EX_CHECK(CRS_ClearFlags(CRS_CLEAR_ALL));
    EX_CHECK(CRS_Enable());
}

static void ManualMeasure(void)
{
    CRS_StatusTypeDef st;
    SPL_Status status;
    uint32_t t0;

    uint32_t round;

    ConfigCrs(0U);
    /* ESYNCF is set at every SYNC event. The first SYNC after CEN = 1 only starts the counter:
     * wait for it, clear the flag, and use the capture of the second one. */
    for (round = 0U; round < 2U; round++)
    {
        EX_CHECK(CRS_ClearFlags(CRS_ICR_ESYNCC));
        t0 = Ex_Millis();
        do
        {
            status = CRS_GetStatus(&st);
            CheckCrs(status, &st, (uint32_t)__LINE__);
            if (Ex_Expired(t0, SYNC_TIMEOUT_MS) != 0U)
            {
                Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__); /* no SYNC: LSE not running? */
            }
        } while ((st.flags & CRS_ISR_ESYNCF) == 0U);
    }
    Ex_Print("manual : ");
    PrintError(&st);
}

int main(void)
{
    CRS_StatusTypeDef st;
    uint8_t ready = 0U;
    uint32_t t0;
    SPL_Status status;

    Ex_Init();
    Ex_Print("\r\nCRS_Hsi48Trim: HSI48 trimmed against LSE\r\n");

    /* LSE: RCC_BDCR is in the backup domain, writable only with DBP = 1. */
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_PWR));
    EX_CHECK(PWR_SetBackupAccess(1U));
    /* Same LSE drive as Basic/ex_rtc.c (RTC_LSEStart refuses a different drive while the LSE
     * runs: the backup domain keeps it across a reset). */
    EX_WAIT(RTC_LSEStart(LSE_DRIVE, 0U), 5U); /* BUSY: LSERDY still falling after LSEON = 0 */
    EX_WAIT_FLAG(RTC_LSEReady(&ready), ready, 3000U); /* crystal start-up up to ~2 s */
    EX_CHECK(RCC_StartOsc(RCC_OSC_HSI48));
    EX_WAIT_FLAG(RCC_GetOscReady(RCC_OSC_HSI48, &ready), ready, 10U);
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_CRS));

    ManualMeasure();

    ConfigCrs(1U);
    t0 = Ex_Millis();
    status = CRS_TrySyncOk(&st);
    while (status == SPL_WOULD_BLOCK)
    {
        if (Ex_Expired(t0, SYNC_TIMEOUT_MS) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
        status = CRS_TrySyncOk(&st);
    }
    CheckCrs(status, &st, (uint32_t)__LINE__);
    Ex_Print("auto   : SYNCOK after ");
    Ex_PrintU32(Ex_Millis() - t0);
    Ex_Print(" ms\r\n");

    for (;;)
    {
        Ex_DelayMs(1000U);
        /* Flags are sticky: clear, then wait for the next SYNCOK. */
        EX_CHECK(CRS_ClearFlags(CRS_ICR_SYNCOKC | CRS_ICR_SYNCWARNC | CRS_ICR_ESYNCC));
        t0 = Ex_Millis();
        status = CRS_TrySyncOk(&st);
        while (status == SPL_WOULD_BLOCK)
        {
            if (Ex_Expired(t0, SYNC_TIMEOUT_MS) != 0U)
            {
                Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
            }
            status = CRS_TrySyncOk(&st);
        }
        CheckCrs(status, &st, (uint32_t)__LINE__);
        Ex_Print("auto   : ");
        PrintError(&st);
        Ex_LedToggle();
    }
}

#else /* !SPL_G0_HAS_CRS */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nCRS_Hsi48Trim: needs a SKU with CRS\r\n");
    for (;;)
    {
    }
}

#endif /* SPL_G0_HAS_CRS */
