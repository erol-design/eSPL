/* SPDX-License-Identifier: MIT */
/* FLASH_OptionBytes: reads the user option bytes and prints them decoded: read-out protection
 * level, brown-out reset level, reset on Stop / Standby / Shutdown entry, watchdog modes, boot
 * configuration (with the resulting boot source), dual bank (STM32G47x/G48x), SRAM parity and
 * CCM SRAM erase, NRST pin mode; then the flash geometry, the write protection (WRP) areas, the
 * proprietary code readout protection (PCROP) areas, the securable areas and the latched ECC
 * event. Nothing is programmed: a wrong option byte can lock the device for ever (RDP level 2,
 * BOOT_LOCK) and option programming is outside the driver scope on purpose.
 *
 * Address arithmetic (RM0440 3.4 / 4.4 / 5.4, sections "Write protection" and "PCROP"):
 *   WRP area  = base + STRT * page .. base + (END + 1) * page - 1, no area when STRT > END.
 *   PCROP area = base + STRT * unit .. base + (END + 1) * unit - 1, no area when STRT > END;
 *               unit = 8 bytes (one double word), 16 bytes on STM32G47x/G48x with DBANK = 0.
 *   page = 2 KB, 4 KB on STM32G47x/G48x with DBANK = 0 (FLASH_GetGeometry). base = 0x08000000
 *   for bank 1 registers, 0x08040000 for bank 2 registers with DBANK = 1 (RM0440 Table 7: bank 2
 *   always starts there, also on 256 KB and 128 KB parts). With DBANK = 0 the bank 2 registers
 *   describe further areas of the whole memory (offsets from 0x08000000).
 *   Securable area = the first SEC_SIZE pages of the bank (0 = none).
 *
 * Shows: FLASH_GetOptionRegister is a plain read (no unlock); fields that a SKU does not have are
 * printed only where the CMSIS header defines them, so the file builds for every G4; several bits
 * are active low (nBOOT0, nRST_STOP ...), the text says what the value means. Driver gap: the
 * FLASH driver reads only OPTR, so WRPxyR, PCROPxSR/ER and SECxR are read directly from the
 * registers here (read only). CMSIS gap: the STM32G491xx header defines the WRP fields with 7 bits
 * and the PCROP fields with 15 bits, RM0440 5.7 (category 4, 256 pages) gives 8 and 16 bits; this
 * example uses the RM widths for STM32G491xx / STM32G4A1xx. */
#include "ex_board.h"

#define RDP_LEVEL0 0xAAU
#define RDP_LEVEL2 0xCCU
#define BANK2_BASE 0x08040000UL /* RM0440 Table 7, dual-bank mode */

#if defined(STM32G491xx) || defined(STM32G4A1xx)
#define WRP_FIELD 0xFFUL     /* RM0440 5.7: WRP1x_STRT/END [7:0] */
#define PCROP_FIELD 0xFFFFUL /* RM0440 5.7: PCROP1_STRT/END [15:0] */
#else
#define WRP_FIELD (FLASH_WRP1AR_WRP1A_STRT_Msk >> FLASH_WRP1AR_WRP1A_STRT_Pos)
#define PCROP_FIELD (FLASH_PCROP1SR_PCROP1_STRT_Msk >> FLASH_PCROP1SR_PCROP1_STRT_Pos)
#endif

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
    uint32_t rdp = (optr & FLASH_OPTR_RDP_Msk) >> FLASH_OPTR_RDP_Pos;

    Ex_Print("  RDP        = ");
    Ex_PrintHex(rdp);
    if (rdp == RDP_LEVEL0)
    {
        Ex_Print(": level 0, no read-out protection\r\n");
    }
    else if (rdp == RDP_LEVEL2)
    {
        Ex_Print(": level 2, debug and boot from RAM / system memory disabled for ever\r\n");
    }
    else
    {
        Ex_Print(": level 1, flash not readable by the debugger\r\n");
    }
}

static void PrintBor(uint32_t optr)
{
    static const char *const levels[5] = {"1.7 V", "2.0 V", "2.2 V", "2.5 V", "2.8 V"};
    uint32_t lev = (optr & FLASH_OPTR_BOR_LEV_Msk) >> FLASH_OPTR_BOR_LEV_Pos;

    Ex_Print("  BOR_LEV    = ");
    Ex_PrintU32(lev);
    Ex_Print((lev < 5U) ? ": reset threshold about " : ": reserved value");
    Ex_Print((lev < 5U) ? levels[lev] : "");
    Ex_Print("\r\n");
}

/* RM0440 2.6 Table 5: BOOT_LOCK = 1 forces main flash; else BOOT0 from the option bit
 * (nSWBOOT0 = 0, BOOT0 = inverted nBOOT0) or the PB8-BOOT0 pin, and nBOOT1 selects system memory
 * or SRAM1 for BOOT0 = 1. BOOT_LOCK is in FLASH_SEC1R (direct read, no driver API). */
static void PrintBootSource(uint32_t optr)
{
    Ex_Print("  boot source: ");
    if ((FLASH->SEC1R & FLASH_SEC1R_BOOT_LOCK) != 0U)
    {
        Ex_Print("main flash (BOOT_LOCK = 1)\r\n");
        return;
    }
    if ((optr & FLASH_OPTR_nSWBOOT0) != 0U)
    {
        Ex_Print("PB8-BOOT0 pin low = main flash, high = ");
    }
    else if ((optr & FLASH_OPTR_nBOOT0) != 0U)
    {
        Ex_Print("main flash (BOOT0 = nBOOT0 inverted = 0)\r\n");
        return;
    }
    else
    {
        Ex_Print("BOOT0 = 1 from the option bit: ");
    }
    Ex_Print(((optr & FLASH_OPTR_nBOOT1) != 0U) ? "system memory\r\n" : "SRAM1\r\n");
}

static void PrintOptions(uint32_t optr)
{
    Ex_Print("FLASH_OPTR = ");
    Ex_PrintHex(optr);
    Ex_Print("\r\n");
    PrintRdp(optr);
    PrintBor(optr);
    PrintBit("nRST_STOP  ", optr, FLASH_OPTR_nRST_STOP, "Stop entry allowed",
             "Stop entry causes a reset");
    PrintBit("nRST_STDBY ", optr, FLASH_OPTR_nRST_STDBY, "Standby entry allowed",
             "Standby entry causes a reset");
    PrintBit("nRST_SHDW  ", optr, FLASH_OPTR_nRST_SHDW, "Shutdown entry allowed",
             "Shutdown entry causes a reset");
    PrintBit("IWDG_SW    ", optr, FLASH_OPTR_IWDG_SW, "IWDG started by software",
             "IWDG runs from reset (hardware watchdog)");
    PrintBit("IWDG_STOP  ", optr, FLASH_OPTR_IWDG_STOP, "IWDG runs in Stop", "IWDG frozen in Stop");
    PrintBit("IWDG_STDBY ", optr, FLASH_OPTR_IWDG_STDBY, "IWDG runs in Standby",
             "IWDG frozen in Standby");
    PrintBit("WWDG_SW    ", optr, FLASH_OPTR_WWDG_SW, "WWDG started by software",
             "WWDG runs from reset");
#if defined(FLASH_OPTR_BFB2)
    PrintBit("BFB2       ", optr, FLASH_OPTR_BFB2, "dual-bank boot enabled",
             "dual-bank boot disabled");
#endif
#if defined(FLASH_OPTR_DBANK)
    PrintBit("DBANK      ", optr, FLASH_OPTR_DBANK, "dual bank, 2 KB pages, 64-bit reads",
             "single bank, 4 KB pages, 128-bit reads");
#endif
#if defined(FLASH_OPTR_PB4_PUPEN)
    PrintBit("PB4_PUPEN  ", optr, FLASH_OPTR_PB4_PUPEN,
             "USB PD dead battery off, NJTRST pull-up on",
             "USB PD dead battery on, NJTRST pull-up off");
#endif
    PrintBit("nBOOT1     ", optr, FLASH_OPTR_nBOOT1, "BOOT0 = 1 boots system memory",
             "BOOT0 = 1 boots SRAM1");
    PrintBit("SRAM_PE    ", optr, FLASH_OPTR_SRAM_PE, "SRAM1 / CCM SRAM parity check off",
             "SRAM1 / CCM SRAM parity check on");
    PrintBit("CCMSRAM_RST", optr, FLASH_OPTR_CCMSRAM_RST, "CCM SRAM kept on system reset",
             "CCM SRAM erased on system reset");
    PrintBit("nSWBOOT0   ", optr, FLASH_OPTR_nSWBOOT0, "BOOT0 from the PB8-BOOT0 pin",
             "BOOT0 from the nBOOT0 option bit");
    PrintBit("nBOOT0     ", optr, FLASH_OPTR_nBOOT0, "nBOOT0 option = 1", "nBOOT0 option = 0");
    Ex_Print("  NRST_MODE  = ");
    Ex_PrintU32((optr & FLASH_OPTR_NRST_MODE_Msk) >> FLASH_OPTR_NRST_MODE_Pos);
    Ex_Print(" (1 reset input only, 2 GPIO PG10, 3 bidirectional reset)\r\n");
    PrintBit("IRHEN      ", optr, FLASH_OPTR_IRHEN, "internal resets drive NRST low",
             "internal resets give only a pulse on NRST");
    PrintBootSource(optr);
}

/* One WRP register: area from STRT (bits 6/7:0) to END (bits 22/23:16), in pages. */
static void PrintWrp(const char *name, uint32_t reg, uint32_t base, uint32_t page_size)
{
    uint32_t strt = reg & WRP_FIELD;
    uint32_t end = (reg >> 16U) & WRP_FIELD;

    Ex_Print("  ");
    Ex_Print(name);
    Ex_Print(" pages ");
    Ex_PrintU32(strt);
    Ex_Print("..");
    Ex_PrintU32(end);
    if (strt > end)
    {
        Ex_Print(": no area\r\n");
        return;
    }
    Ex_Print(": ");
    Ex_PrintHex(base + (strt * page_size));
    Ex_Print(" .. ");
    Ex_PrintHex(base + ((end + 1U) * page_size) - 1U);
    Ex_Print(" write protected\r\n");
}

static void PrintPcrop(const char *name, uint32_t sr, uint32_t er, uint32_t base, uint32_t unit)
{
    uint32_t strt = sr & PCROP_FIELD;
    uint32_t end = er & PCROP_FIELD;

    Ex_Print("  ");
    Ex_Print(name);
    Ex_Print(" offsets ");
    Ex_PrintHex(strt);
    Ex_Print("..");
    Ex_PrintHex(end);
    if (strt > end)
    {
        Ex_Print(": no area\r\n");
        return;
    }
    Ex_Print(": ");
    Ex_PrintHex(base + (strt * unit));
    Ex_Print(" .. ");
    Ex_PrintHex(base + ((end + 1U) * unit) - 1U);
    Ex_Print(" execute only\r\n");
}

static void PrintProtection(const FLASH_GeometryTypeDef *geo)
{
    /* Driver gap: no API for these registers; direct read-only access. */
#if defined(FLASH_WRP2AR_WRP2A_STRT_Msk)
    const uint32_t bank2 = (geo->banks == 2U) ? BANK2_BASE : FLASH_BASE;
#endif
    const uint32_t unit = (geo->page_size == 4096U) ? 16U : 8U; /* DBANK = 0 on G47x: 16 B */
    uint32_t pcrop1er = FLASH->PCROP1ER;

    Ex_Print("write protection (page ");
    Ex_PrintU32(geo->page_size);
    Ex_Print(" bytes):\r\n");
    PrintWrp("WRP1A", FLASH->WRP1AR, FLASH_BASE, geo->page_size);
    PrintWrp("WRP1B", FLASH->WRP1BR, FLASH_BASE, geo->page_size);
#if defined(FLASH_WRP2AR_WRP2A_STRT_Msk)
    PrintWrp("WRP2A", FLASH->WRP2AR, bank2, geo->page_size);
    PrintWrp("WRP2B", FLASH->WRP2BR, bank2, geo->page_size);
#endif
    Ex_Print("PCROP (unit ");
    Ex_PrintU32(unit);
    Ex_Print(" bytes):\r\n");
    PrintPcrop("PCROP1", FLASH->PCROP1SR, pcrop1er, FLASH_BASE, unit);
#if defined(FLASH_PCROP2SR_PCROP2_STRT_Msk)
    PrintPcrop("PCROP2", FLASH->PCROP2SR, FLASH->PCROP2ER, bank2, unit);
#endif
    PrintBit("PCROP_RDP  ", pcrop1er, FLASH_PCROP1ER_PCROP_RDP,
             "PCROP areas erased when RDP goes from level 1 to 0",
             "PCROP areas kept when RDP goes from level 1 to 0");
    Ex_Print("securable area: bank 1 first ");
    Ex_PrintU32((FLASH->SEC1R & FLASH_SEC1R_SEC_SIZE1_Msk) >> FLASH_SEC1R_SEC_SIZE1_Pos);
    Ex_Print(" pages");
#if defined(FLASH_SEC2R_SEC_SIZE2_Msk)
    Ex_Print(", bank 2 first ");
    Ex_PrintU32((FLASH->SEC2R & FLASH_SEC2R_SEC_SIZE2_Msk) >> FLASH_SEC2R_SEC_SIZE2_Pos);
    Ex_Print(" pages");
#endif
    Ex_Print(((FLASH->SEC1R & FLASH_SEC1R_BOOT_LOCK) != 0U)
                 ? ", BOOT_LOCK = 1 (boot from flash only)\r\n"
                 : ", BOOT_LOCK = 0\r\n");
}

static void PrintGeometry(const FLASH_GeometryTypeDef *geo)
{
    Ex_Print("flash ");
    Ex_PrintU32(geo->size_kb);
    Ex_Print(" KB, banks ");
    Ex_PrintU32(geo->banks);
    Ex_Print(", page ");
    Ex_PrintU32(geo->page_size);
    Ex_Print(" bytes, pages per bank ");
    Ex_PrintU32(geo->pages_per_bank);
    if (geo->banks == 2U)
    {
        Ex_Print(", bank 2 at ");
        Ex_PrintHex(BANK2_BASE);
    }
    Ex_Print("\r\n");
}

static void PrintEcc(void)
{
    FLASH_EccTypeDef ecc;

    EX_CHECK(FLASH_GetEcc(&ecc)); /* read only: a clear would lose the latched address */
    if ((ecc.detected == 0U) && (ecc.corrected == 0U))
    {
        Ex_Print("ECC: no event latched\r\n");
    }
    else
    {
        Ex_Print((ecc.detected != 0U) ? "ECC: double error" : "ECC: single error corrected");
        Ex_Print(" in bank ");
        Ex_PrintU32(ecc.bank);
        Ex_Print(", ADDR_ECC ");
        Ex_PrintHex(ecc.address);
        Ex_Print((ecc.system_flash != 0U) ? " (system flash)\r\n" : "\r\n");
    }
}

int main(void)
{
    FLASH_GeometryTypeDef geo;
    uint32_t optr = 0U;

    Ex_Init();
    Ex_Print("\r\nFLASH_OptionBytes: user option bytes (read only)\r\n");

    EX_CHECK(FLASH_GetOptionRegister(&optr));
    PrintOptions(optr);
    EX_CHECK(FLASH_GetGeometry(&geo));
    PrintGeometry(&geo);
    PrintProtection(&geo);
    PrintEcc();

    for (;;)
    {
        Ex_LedToggle();
        Ex_DelayMs(1000U);
    }
}
