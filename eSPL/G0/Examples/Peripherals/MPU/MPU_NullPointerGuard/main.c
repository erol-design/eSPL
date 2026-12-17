/* SPDX-License-Identifier: MIT */
/* MPU_NullPointerGuard: on STM32G0 address 0x00000000 is an alias of the boot memory (main flash
 * after a normal boot), so reading through a NULL pointer does not fail: it silently returns the
 * initial stack pointer and the reset vector. This example first shows that, then makes the
 * first 4 KB at 0x00000000 a no-access MPU region. Press B1 and the program reads through a NULL
 * pointer: the access now raises a HardFault, and the handler prints the stacked PC of the
 * faulting instruction and stops (fast LED blink).
 *
 * Shows:
 *  - the vector table is moved to its flash address 0x08000000 (VTOR) before the region is
 *    enabled: the CMSIS SystemInit leaves VTOR = 0, and the guard must not depend on how vector
 *    fetches through the alias are treated;
 *  - Armv6-M MPU limits (Docs/v0.9_MPU_CONTRACT.md): region size 2^(size + 1) bytes, minimum
 *    256 B, base aligned to the size; regions change only with the MPU disabled; the number of
 *    regions is read at run time (MPU_GetRegionCount);
 *  - MPU_Enable(privileged_default = 1): everything outside the region keeps the default map, so
 *    no other region is needed; in_fault_handlers = 1 keeps the guard active in HardFault / NMI;
 *  - there is no MemManage fault and no fault address register on Cortex-M0+: an MPU violation
 *    is a HardFault, and the stacked PC is the only clue. The handler is the application's
 *    (MPU driver caller duty); a naked entry picks MSP or PSP from EXC_RETURN bit 2
 *    and calls the C report with BL (long range; the report never returns).
 * The guard catches reads, writes and calls through NULL and through small offsets from it
 * (struct members of a NULL struct pointer). */
#include "ex_board.h"

#define GUARD_REGION 0U
#define GUARD_SIZE 11U /* 2^(11 + 1) = 4 KB at 0x00000000 */
#define BLINK_SPIN 200000UL

/* volatile pointer object: the compiler cannot prove it is NULL and must emit the load. */
static const volatile uint32_t *volatile g_null_ptr = (const volatile uint32_t *)0;

void HardFault_Handler(void) __attribute__((naked));
/* used: only the naked asm calls it, which LTO cannot see. */
void HardFault_Report(const uint32_t *frame) __attribute__((used));

void HardFault_Handler(void)
{
    __asm volatile("movs r0, #4          \n"
                   "mov  r1, lr          \n"
                   "tst  r0, r1          \n"
                   "beq  1f              \n"
                   "mrs  r0, psp         \n"
                   "bl   HardFault_Report\n"
                   "1:                   \n"
                   "mrs  r0, msp         \n"
                   "bl   HardFault_Report\n");
}

/* frame: r0, r1, r2, r3, r12, lr, pc, xpsr stacked by the exception entry. */
void HardFault_Report(const uint32_t *frame)
{
    volatile uint32_t spin;

    Ex_Print("\r\nHardFault: stacked PC ");
    Ex_PrintHex(frame[6]);
    Ex_Print(", LR ");
    Ex_PrintHex(frame[5]);
    Ex_Print("\r\n(look the PC up in the map / disassembly: the NULL read)\r\n");
    for (;;)
    {
        Ex_LedToggle(); /* SysTick cannot run here (HardFault has priority -1) */
        for (spin = 0U; spin < BLINK_SPIN; spin++)
        {
        }
    }
}

static void ShowNullRead(void)
{
    Ex_Print("MPU off: *(0x00000000) = ");
    Ex_PrintHex(g_null_ptr[0]);
    Ex_Print(" (initial SP), *(0x00000004) = ");
    Ex_PrintHex(g_null_ptr[1]);
    Ex_Print(" (reset vector)\r\n");
}

static void EnableGuard(void)
{
    MPU_RegionTypeDef region;
    uint32_t count = 0U;
    uint32_t enabled = 0U;

    EX_CHECK(MPU_GetRegionCount(&count));
    Ex_Print("MPU regions: ");
    Ex_PrintU32(count);
    Ex_Print("\r\n");

    /* Vector table at its real address, not through the alias at 0. */
    __disable_irq();
    SCB->VTOR = FLASH_BASE;
    __DSB();
    __ISB();
    __enable_irq();

    EX_CHECK(MPU_Disable()); /* regions change only while the MPU is off */
    region.number = GUARD_REGION;
    region.base = 0x00000000UL;
    region.size = GUARD_SIZE;
    region.srd = 0U;
    region.type = MPU_MEM_STRONGLY_ORDERED;
    region.access = MPU_AP_NONE;
    region.execute = 0U;
    EX_CHECK(MPU_ConfigRegion(&region));
    EX_CHECK(MPU_Enable(1U, 1U));
    EX_CHECK(MPU_IsEnabled(&enabled));
    Ex_Print((enabled != 0U) ? "MPU on: 0x00000000..0x00000FFF no access\r\n"
                             : "MPU not enabled\r\n");
}

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nMPU_NullPointerGuard: NULL reads trap with the MPU\r\n");

    ShowNullRead();
    EnableGuard();
    Ex_Print("press B1 to read through a NULL pointer\r\n");

    for (;;)
    {
        if (Ex_ButtonPressed() != 0U)
        {
            uint32_t value;

            Ex_Print("reading *NULL ...\r\n");
            value = g_null_ptr[0]; /* HardFault here */
            Ex_Print("no fault, value ");
            Ex_PrintHex(value);
            Ex_Print(" (guard not active)\r\n");
            Ex_DelayMs(500U);
        }
        Ex_LedToggle();
        Ex_DelayMs(500U);
    }
}
