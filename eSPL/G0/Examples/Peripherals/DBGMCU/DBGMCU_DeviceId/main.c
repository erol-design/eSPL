/* SPDX-License-Identifier: MIT */
/* DBGMCU_DeviceId: identifies the chip and prepares it for comfortable debugging.
 *  1. Prints DEV_ID / REV_ID (DBG_IDCODE) with the device line and silicon revision, the flash
 *     size and the 96-bit unique ID.
 *  2. Freezes the IWDG and TIM14 while the core is halted by the debugger, starts a 1 s IWDG and
 *     a 1 kHz TIM14 counter, and prints the TIM14 count every second.
 * Halt the program in the debugger for longer than one second and resume: without the freeze
 * the IWDG would reset the MCU during the halt; with it the program continues, and the TIM14
 * count shows no jump (it stopped too). Ex_Millis also pauses: SysTick stops in debug halt.
 *
 * Shows: DBG bus clock first (DBG has its own APB enable on G0; writes with the clock off are
 * refused with SPL_ERR_STATE), DBGMCU_SetFreeze / DBGMCU_GetFreeze, DBGMCU_GetLowPowerDebug
 * (DBG_CR survives a system reset: a value left by an earlier debug session shows up here).
 * ERRATA ES0544 2.2.6 / ES0545 2.2.7 / ES0546 2.2.7 (G050/G051/G061): DBG_APB_FZ1 reads back
 * wrong bits, the read-modify-write in DBGMCU_SetFreeze is refused there: those SKUs write the
 * whole register with DBGMCU_WriteFreeze1 (SPL_G0_ERRATA_DBG_FZ1_READ).
 * The freeze bits are bench settings: whether a product image keeps them is a product decision.
 * The UID is plain memory (UID_BASE): no driver call is needed to read it. */
#include "ex_board.h"

#define IWDG_PRESCALER 3U /* /32: about 1 kHz from LSI */
#define IWDG_RELOAD 1000U /* about 1 s */

static const char *DeviceName(uint16_t dev_id)
{
    const char *name = "unknown";

    switch (dev_id)
    {
    case 0x467U:
        name = "STM32G0B0/G0B1/G0C1";
        break;
    case 0x460U:
        name = "STM32G070/G071/G081";
        break;
    case 0x466U:
        name = "STM32G030/G031/G041";
        break;
    case 0x456U:
        name = "STM32G050/G051/G061";
        break;
    default:
        break;
    }
    return name;
}

/* Revision letters of ES0548 Table 2, valid for DEV_ID 0x467 only. */
static const char *RevisionName(uint16_t dev_id, uint16_t rev_id)
{
    const char *name = "see the errata sheet of the device";

    if (dev_id == 0x467U)
    {
        if (rev_id == 0x1000U)
        {
            name = "A";
        }
        else if (rev_id == 0x1001U)
        {
            name = "Z";
        }
        else if (rev_id == 0x1003U)
        {
            name = "Y";
        }
        else
        {
            name = "not in ES0548";
        }
    }
    return name;
}

static void PrintIdentity(void)
{
    FLASH_GeometryTypeDef geo;
    uint16_t dev_id = 0U;
    uint16_t rev_id = 0U;
    const volatile uint32_t *uid = (const volatile uint32_t *)UID_BASE;

    EX_CHECK(DBGMCU_GetIdCode(&dev_id, &rev_id));
    EX_CHECK(FLASH_GetGeometry(&geo));
    Ex_Print("DEV_ID ");
    Ex_PrintHex(dev_id);
    Ex_Print(" (");
    Ex_Print(DeviceName(dev_id));
    Ex_Print("), REV_ID ");
    Ex_PrintHex(rev_id);
    Ex_Print(" (rev ");
    Ex_Print(RevisionName(dev_id, rev_id));
    Ex_Print(")\r\nflash ");
    Ex_PrintU32(geo.size_kb);
    Ex_Print(" KB, UID ");
    Ex_PrintHex(uid[2]);
    Ex_Print(" ");
    Ex_PrintHex(uid[1]);
    Ex_Print(" ");
    Ex_PrintHex(uid[0]);
    Ex_Print("\r\n");
}

static void SetupFreeze(void)
{
    uint32_t modes = 0U;
    uint8_t iwdg = 0U;
    uint8_t tim14 = 0U;

#if SPL_G0_ERRATA_DBG_FZ1_READ
    EX_CHECK(DBGMCU_WriteFreeze1(DBG_APB_FZ1_DBG_IWDG_STOP)); /* whole APB_FZ1 value */
#else
    EX_CHECK(DBGMCU_SetFreeze(DBGMCU_FREEZE_IWDG, 1U));
#endif
    EX_CHECK(DBGMCU_SetFreeze(DBGMCU_FREEZE_TIM14, 1U)); /* APB_FZ2: no erratum */
    EX_CHECK(DBGMCU_GetFreeze(DBGMCU_FREEZE_IWDG, &iwdg));
    EX_CHECK(DBGMCU_GetFreeze(DBGMCU_FREEZE_TIM14, &tim14));
    EX_CHECK(DBGMCU_GetLowPowerDebug(&modes));
    Ex_Print("freeze in debug halt: IWDG ");
    Ex_PrintU32(iwdg);
    Ex_Print(", TIM14 ");
    Ex_PrintU32(tim14);
    Ex_Print("; DBG_CR low-power debug ");
    Ex_PrintHex(modes);
    Ex_Print("\r\n");
}

static void StartTim14(void)
{
    TIM_BaseInitTypeDef base;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_TIM14));
    base.prescaler = (SystemCoreClock / 1000U) - 1U; /* 1 kHz counter (16 MHz -> 15999) */
    base.period = 0xFFFFU;
    base.auto_reload_preload = 0U;
    EX_CHECK(TIM_BaseInit(TIM14, &base));
    EX_CHECK(TIM_GenerateUpdate(TIM14)); /* load PSC */
    EX_CHECK(TIM_Enable(TIM14, 1U));
}

static void StartIwdg(void)
{
    EX_CHECK(IWDG_Start()); /* irreversible until the next reset */
    EX_WAIT(IWDG_SetPrescalerReload(IWDG_PRESCALER, IWDG_RELOAD), 10U);
    EX_WAIT(IWDG_UpdateStatus(), 10U);
    EX_CHECK(IWDG_Refresh());
}

int main(void)
{
    uint32_t last_print;

    Ex_Init();
    Ex_Print("\r\nDBGMCU_DeviceId: identity and debug freeze\r\n");

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DBG)); /* DBGMCU caller duty */
    PrintIdentity();
    SetupFreeze();
    StartTim14();
    StartIwdg();
    Ex_Print("halt in the debugger > 1 s and resume: no IWDG reset\r\n");

    last_print = Ex_Millis();
    for (;;)
    {
        EX_CHECK(IWDG_Refresh());
        if (Ex_Expired(last_print, 1000U) != 0U)
        {
            uint32_t count = 0U;
            uint8_t uif = 0U;

            last_print = Ex_Millis();
            EX_CHECK(TIM_GetCounter(TIM14, &count, &uif));
            Ex_Print("TIM14 count ");
            Ex_PrintU32(count);
            Ex_Print(", Ex_Millis ");
            Ex_PrintU32(last_print);
            Ex_Print("\r\n");
            Ex_LedToggle();
        }
        Ex_DelayMs(100U);
    }
}
