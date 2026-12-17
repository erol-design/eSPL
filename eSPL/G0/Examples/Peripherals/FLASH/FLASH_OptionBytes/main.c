/* SPDX-License-Identifier: MIT */
/* FLASH_OptionBytes: reads the user option bytes (FLASH_OPTR) and prints them decoded: read-out
 * protection level, brown-out reset, reset behaviour in Stop / Standby / Shutdown, watchdog
 * start mode and freeze, bank configuration, SRAM parity, boot selection, NRST pin mode. Also
 * prints the flash geometry, the wait states and the ECC status. Nothing is programmed: changing
 * option bytes can lock the device (RDP, BOOT_LOCK, ES0548 2.2.9) and is left out on purpose.
 *
 * Shows: FLASH_GetOptionRegister is a plain read (no unlock, no OPTLOCK sequence needed); the
 * OPTR fields differ per SKU (BOR, nRST_SHDW, DUAL_BANK, NRST_MODE, IRHEN exist only on some
 * devices) and are printed only where the CMSIS header defines them, so the same file builds
 * for every G0; FLASH_GetEcc reads the latched ECC event without clearing it (a clear would lose
 * the address). Several bits are active low (nBOOT0, nRST_STOP ...): the decoded text says what
 * the value means, not only 0 or 1. */
#include "ex_board.h"

#define RDP_LEVEL0 0xAAU
#define RDP_LEVEL2 0xCCU

/* One OPTR bit: name, value, and the meaning of the current value. */
static void PrintBit(const char *name, uint32_t optr, uint32_t mask, const char *if_one,
                     const char *if_zero)
{
    uint8_t one = ((optr & mask) != 0U) ? 1U : 0U;

    Ex_Print("  ");
    Ex_Print(name);
    Ex_Print((one != 0U) ? " = 1: " : " = 0: ");
    Ex_Print((one != 0U) ? if_one : if_zero);
    Ex_Print("\r\n");
}

static void PrintRdp(uint32_t optr)
{
    uint32_t rdp = optr & FLASH_OPTR_RDP_Msk;

    Ex_Print("  RDP = ");
    Ex_PrintHex(rdp);
    if (rdp == RDP_LEVEL0)
    {
        Ex_Print(": level 0, no read-out protection\r\n");
    }
    else if (rdp == RDP_LEVEL2)
    {
        Ex_Print(": level 2, debug disabled for ever\r\n");
    }
    else
    {
        Ex_Print(": level 1, flash not readable by the debugger\r\n");
    }
}

#if defined(FLASH_OPTR_BOR_EN)
static void PrintBor(uint32_t optr)
{
    /* BORR_LEV / BORF_LEV: 0..3 = about 2.1 / 2.3 / 2.6 / 2.9 V rising, 2.0 / 2.2 / 2.5 /
     * 2.8 V falling (datasheet table "reset and power control block"). */
    PrintBit("BOR_EN    ", optr, FLASH_OPTR_BOR_EN, "BOR levels below are used",
             "BOR off, only the fixed POR/PDR");
    Ex_Print("  BORR_LEV  = ");
    Ex_PrintU32((optr & FLASH_OPTR_BORR_LEV_Msk) >> FLASH_OPTR_BORR_LEV_Pos);
    Ex_Print(", BORF_LEV = ");
    Ex_PrintU32((optr & FLASH_OPTR_BORF_LEV_Msk) >> FLASH_OPTR_BORF_LEV_Pos);
    Ex_Print("\r\n");
}
#endif

static void PrintOptions(uint32_t optr)
{
    Ex_Print("FLASH_OPTR = ");
    Ex_PrintHex(optr);
    Ex_Print("\r\n");
    PrintRdp(optr);
#if defined(FLASH_OPTR_BOR_EN)
    PrintBor(optr);
#endif
    PrintBit("nRST_STOP ", optr, FLASH_OPTR_nRST_STOP, "Stop entry allowed",
             "Stop entry causes a reset");
    PrintBit("nRST_STDBY", optr, FLASH_OPTR_nRST_STDBY, "Standby entry allowed",
             "Standby entry causes a reset");
#if defined(FLASH_OPTR_nRST_SHDW)
    PrintBit("nRST_SHDW ", optr, FLASH_OPTR_nRST_SHDW, "Shutdown entry allowed",
             "Shutdown entry causes a reset");
#endif
    PrintBit("IWDG_SW   ", optr, FLASH_OPTR_IWDG_SW, "IWDG started by software",
             "IWDG runs from reset (hardware watchdog)");
    PrintBit("IWDG_STOP ", optr, FLASH_OPTR_IWDG_STOP, "IWDG runs in Stop", "IWDG frozen in Stop");
    PrintBit("IWDG_STDBY", optr, FLASH_OPTR_IWDG_STDBY, "IWDG runs in Standby",
             "IWDG frozen in Standby");
    PrintBit("WWDG_SW   ", optr, FLASH_OPTR_WWDG_SW, "WWDG started by software",
             "WWDG runs from reset");
#if defined(FLASH_OPTR_DUAL_BANK)
    PrintBit("DUAL_BANK ", optr, FLASH_OPTR_DUAL_BANK, "dual bank (256 KB parts)",
             "single bank (256 KB parts; 512 KB parts are always dual)");
    PrintBit("nSWAP_BANK", optr, FLASH_OPTR_nSWAP_BANK, "bank 1 at 0x08000000",
             "banks swapped, bank 2 at 0x08000000");
#endif
    PrintBit("RAM_PARITY", optr, FLASH_OPTR_RAM_PARITY_CHECK, "SRAM parity check off",
             "SRAM parity check on");
    PrintBit("nBOOT_SEL ", optr, FLASH_OPTR_nBOOT_SEL, "boot from nBOOT0 option bit",
             "boot from the PA14-BOOT0 pin");
    PrintBit("nBOOT1    ", optr, FLASH_OPTR_nBOOT1, "BOOT0 = 1 boots system memory",
             "BOOT0 = 1 boots SRAM");
    PrintBit("nBOOT0    ", optr, FLASH_OPTR_nBOOT0, "nBOOT0 option: main flash",
             "nBOOT0 option: system memory / SRAM");
#if defined(FLASH_OPTR_NRST_MODE)
    Ex_Print("  NRST_MODE = ");
    Ex_PrintU32((optr & FLASH_OPTR_NRST_MODE_Msk) >> FLASH_OPTR_NRST_MODE_Pos);
    Ex_Print(" (1 reset input only, 2 GPIO PF2, 3 bidirectional reset)\r\n");
#endif
#if defined(FLASH_OPTR_IRHEN)
    PrintBit("IRHEN     ", optr, FLASH_OPTR_IRHEN, "internal resets drive NRST low",
             "internal resets give only a pulse on NRST");
#endif
}

static void PrintGeometry(void)
{
    FLASH_GeometryTypeDef geo;
    uint32_t latency = 0U;

    EX_CHECK(FLASH_GetGeometry(&geo));
    EX_CHECK(FLASH_GetLatency(&latency));
    Ex_Print("flash ");
    Ex_PrintU32(geo.size_kb);
    Ex_Print(" KB, banks ");
    Ex_PrintU32(geo.banks);
    Ex_Print(", pages per bank ");
    Ex_PrintU32(geo.pages_per_bank);
    if (geo.banks == 2U)
    {
        Ex_Print(", bank 2 base ");
        Ex_PrintHex(geo.bank2_base);
        Ex_Print((geo.swapped != 0U) ? " (swapped)" : "");
    }
    Ex_Print(", latency ");
    Ex_PrintU32(latency);
    Ex_Print(" WS\r\n");
}

static void PrintEcc(void)
{
    FLASH_EccTypeDef ecc;

    EX_CHECK(FLASH_GetEcc(&ecc));
    if ((ecc.detected == 0U) && (ecc.corrected == 0U))
    {
        Ex_Print("ECC: no event latched\r\n");
    }
    else
    {
        Ex_Print((ecc.detected != 0U) ? "ECC: double error" : "ECC: single error corrected");
        Ex_Print(" in bank ");
        Ex_PrintU32(ecc.bank);
        Ex_Print(", double word offset ");
        Ex_PrintHex(ecc.address);
        Ex_Print((ecc.system_flash != 0U) ? " (system flash)\r\n" : "\r\n");
    }
}

int main(void)
{
    uint32_t optr = 0U;

    Ex_Init();
    Ex_Print("\r\nFLASH_OptionBytes: user option bytes (read only)\r\n");

    EX_CHECK(FLASH_GetOptionRegister(&optr));
    PrintOptions(optr);
    PrintGeometry();
    PrintEcc();

    for (;;)
    {
        Ex_LedToggle();
        Ex_DelayMs(1000U);
    }
}
