/* SPDX-License-Identifier: MIT */
/* DBGMCU_DeviceId: identifies the chip and prepares it for comfortable debugging.
 *  1. Prints DEV_ID / REV_ID (DBGMCU_IDCODE) with the device line and the silicon revision
 *     letter (it selects which errata apply), the flash size (FLASH_GetGeometry) and the 96-bit
 *     unique ID.
 *  2. Freezes the IWDG and TIM6 while the core is halted by the debugger, starts a 1 s IWDG and
 *     a 1 kHz TIM6 counter, and prints the TIM6 count every second.
 *       IWDG: LSI 32 kHz / 32 (prescaler code 3) = 1 kHz, reload 1000 -> about 1 s.
 *       TIM6: 16 MHz / 16000 = 1 kHz, period 0xFFFF (wraps after 65.5 s).
 * Halt the program in the debugger for longer than one second and resume: without the freeze
 * the IWDG would reset the MCU during the halt; with it the program continues, and the TIM6
 * count shows no jump (it stopped too). Ex_Millis also pauses: SysTick stops in debug halt.
 * Without a debugger the freeze bits have no effect.
 * Shows: DBGMCU needs no RCC clock on STM32G4 (PPB, 0xE0042000), DBGMCU_SetFreeze /
 * DBGMCU_GetFreeze (read-modify-write of one bit: a debugger script may share the register),
 * DBGMCU_GetLowPowerDebug (DBGMCU_CR survives a system reset, only power-on reset clears it: a
 * value left by an earlier debug session shows up here), the IWDG start order (IWDG_Start, then
 * prescaler / reload with a bounded IWDG_UpdateStatus wait), refresh only in the main loop.
 * The freeze bits are bench settings: whether a product image keeps them is a product decision.
 * The UID is plain memory (UID_BASE): no driver call is needed to read it (no driver API). */
#include "ex_board.h"

#define IWDG_PRESCALER 3U /* /32: about 1 kHz from LSI */
#define IWDG_RELOAD 1000U /* about 1 s */

static const char *DeviceName(uint16_t dev_id)
{
    const char *name = "not in RM0440 Rev 9 (G411/G414?)";

    switch (dev_id)
    {
    case 0x468U:
        name = "STM32G431/G441 (category 2)";
        break;
    case 0x469U:
        name = "STM32G471/G473/G474/G483/G484 (category 3)";
        break;
    case 0x479U:
        name = "STM32G491/G4A1 (category 4)";
        break;
    default:
        break;
    }
    return name;
}

/* Revision letters of ES0430 / ES0431 Rev 10 (DEV_ID 0x468 / 0x469) and ES0523 Rev 7 (0x479). */
static const char *RevisionName(uint16_t dev_id, uint16_t rev_id)
{
    const char *name = "not in the errata sheets";

    if ((dev_id == 0x468U) || (dev_id == 0x469U))
    {
        if (rev_id == 0x2001U)
        {
            name = "Z";
        }
        else if (rev_id == 0x2002U)
        {
            name = "Y";
        }
        else if (rev_id == 0x2003U)
        {
            name = "X";
        }
        else
        {
            /* name stays "not in the errata sheets" */
        }
    }
    else if (dev_id == 0x479U)
    {
        if (rev_id == 0x1000U)
        {
            name = "A";
        }
        else if (rev_id == 0x1001U)
        {
            name = "Z";
        }
        else
        {
            /* name stays "not in the errata sheets" */
        }
    }
    else
    {
        /* unknown device line */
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
    Ex_Print(" KB, ");
    Ex_PrintU32(geo.banks);
    Ex_Print(" bank(s), page ");
    Ex_PrintU32(geo.page_size);
    Ex_Print(" B; UID ");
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
    uint8_t tim6 = 0U;

    EX_CHECK(DBGMCU_SetFreeze(DBGMCU_FZ_IWDG, 1U));
    EX_CHECK(DBGMCU_SetFreeze(DBGMCU_FZ_TIM6, 1U));
    EX_CHECK(DBGMCU_GetFreeze(DBGMCU_FZ_IWDG, &iwdg));
    EX_CHECK(DBGMCU_GetFreeze(DBGMCU_FZ_TIM6, &tim6));
    EX_CHECK(DBGMCU_GetLowPowerDebug(&modes));
    Ex_Print("freeze in debug halt: IWDG ");
    Ex_PrintU32(iwdg);
    Ex_Print(", TIM6 ");
    Ex_PrintU32(tim6);
    Ex_Print("; DBGMCU_CR low-power debug ");
    Ex_PrintHex(modes);
    Ex_Print("\r\n");
}

static void StartTim6(void)
{
    TIM_BaseInitTypeDef base;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_TIM6));
    base.prescaler = (SystemCoreClock / 1000U) - 1U; /* 1 kHz counter (16 MHz -> 15999) */
    base.period = 0xFFFFU;
    base.auto_reload_preload = 0U;
    EX_CHECK(TIM_BaseInit(TIM6, &base));
    EX_CHECK(TIM_GenerateUpdate(TIM6)); /* load PSC (always preloaded) */
    EX_CHECK(TIM_Enable(TIM6, 1U));
}

static void StartIwdg(void)
{
    EX_CHECK(IWDG_Start()); /* irreversible until the next reset; starts the LSI */
    EX_WAIT(IWDG_SetPrescalerReload(IWDG_PRESCALER, IWDG_RELOAD), 10U);
    EX_WAIT(IWDG_UpdateStatus(), 10U); /* PVU / RVU clear: new timing active */
    EX_CHECK(IWDG_Refresh());
}

int main(void)
{
    uint32_t last_print;

    Ex_Init();
    Ex_Print("\r\nDBGMCU_DeviceId: identity and debug freeze\r\n");

    PrintIdentity();
    SetupFreeze();
    StartTim6();
    StartIwdg();
    Ex_Print("halt in the debugger > 1 s and resume: no IWDG reset\r\n");

    last_print = Ex_Millis();
    for (;;)
    {
        EX_CHECK(IWDG_Refresh()); /* main loop only, every 100 ms (timeout about 1 s) */
        if (Ex_Expired(last_print, 1000U) != 0U)
        {
            uint32_t count = 0U;
            uint8_t uif = 0U;

            last_print = Ex_Millis();
            EX_CHECK(TIM_GetCounter(TIM6, &count, &uif));
            Ex_Print("TIM6 count ");
            Ex_PrintU32(count);
            Ex_Print(", Ex_Millis ");
            Ex_PrintU32(last_print);
            Ex_Print("\r\n");
            Ex_LedToggle();
        }
        Ex_DelayMs(100U);
    }
}
