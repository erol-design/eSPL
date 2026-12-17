/* SPDX-License-Identifier: MIT */
/* SYSCFG_InterruptLines: G0 shares one NVIC vector between several sources (EXTI lines 0 and 1
 * use EXTI0_1_IRQn, vector 5). The SYSCFG interrupt line status register ITLINE5 tells the
 * handler in one read which of them is pending. The example raises EXTI line 0, then line 1, then
 * both together by software (EXTI_SoftwareTrigger, no pin involved) and the handler dispatches by
 * the ITLINE5 bits; the main loop prints what the handler saw in each entry. Before that the
 * SYSCFG state is printed: memory mapped at address 0, the set-only locks and the SRAM parity
 * flag.
 *
 * Shows: SYSCFG bus clock first (caller duty of every SYSCFG call); SYSCFG_GetMemoryMode (MEM_MODE
 * follows the boot pins / option bytes after reset: 0 or 2 = main flash at 0x00000000);
 * SYSCFG_GetInterruptLineStatus with the vector number as line index; two pending sources in a
 * single handler entry (triggered with interrupts masked); the handler clears each EXTI pending
 * bit itself (EXTI caller duty). The lines are configured without an edge (EXTI_TRIGGER_NONE):
 * only the software trigger can raise them, PA0 / PA1 are not used. */
#include "ex_board.h"

#define VECTOR_EXTI0_1 ((uint32_t)EXTI0_1_IRQn) /* ITLINE index = vector number */
#define LOG_SIZE 8U

static volatile uint32_t g_log[LOG_SIZE]; /* ITLINE5 value at each handler entry */
static volatile uint32_t g_entries;

void EXTI0_1_IRQHandler(void);

void EXTI0_1_IRQHandler(void)
{
    uint32_t status = 0U;

    EX_CHECK(SYSCFG_GetInterruptLineStatus(VECTOR_EXTI0_1, &status));
    if (g_entries < LOG_SIZE)
    {
        g_log[g_entries] = status;
    }
    g_entries++;
    if ((status & SYSCFG_ITLINE5_SR_EXTI0) != 0U)
    {
        EX_CHECK(EXTI_ClearPending(0U)); /* line 0 work would go here */
    }
    if ((status & SYSCFG_ITLINE5_SR_EXTI1) != 0U)
    {
        EX_CHECK(EXTI_ClearPending(1U)); /* line 1 work would go here */
    }
}

static void PrintSystemState(void)
{
    uint32_t mode = 0U;
    uint32_t locks = 0U;
    uint8_t parity = 0U;

    EX_CHECK(SYSCFG_GetMemoryMode(&mode));
    EX_CHECK(SYSCFG_GetLocks(&locks));
    EX_CHECK(SYSCFG_GetParityError(&parity));
    Ex_Print("MEM_MODE ");
    Ex_PrintU32(mode);
    if (mode == (uint32_t)SYSCFG_MEM_SYSTEM)
    {
        Ex_Print(": system memory at 0x00000000\r\n");
    }
    else if (mode == (uint32_t)SYSCFG_MEM_SRAM)
    {
        Ex_Print(": SRAM at 0x00000000\r\n");
    }
    else
    {
        Ex_Print(": main flash at 0x00000000\r\n");
    }
    Ex_Print("CFGR2 locks ");
    Ex_PrintHex(locks);
    Ex_Print(" (set-only, cleared by a system reset)\r\nSRAM parity error flag ");
    Ex_PrintU32(parity);
    Ex_Print("\r\n");
}

static void PrintEntry(uint32_t index, uint32_t status)
{
    Ex_Print("entry ");
    Ex_PrintU32(index + 1U);
    Ex_Print(": ITLINE5 = ");
    Ex_PrintHex(status);
    Ex_Print(" ->");
    if ((status & SYSCFG_ITLINE5_SR_EXTI0) != 0U)
    {
        Ex_Print(" EXTI0");
    }
    if ((status & SYSCFG_ITLINE5_SR_EXTI1) != 0U)
    {
        Ex_Print(" EXTI1");
    }
    Ex_Print("\r\n");
}

int main(void)
{
    uint32_t shown = 0U;
    uint32_t round;

    Ex_Init();
    Ex_Print("\r\nSYSCFG_InterruptLines: one vector, two sources, ITLINE5 dispatch\r\n");

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_SYSCFG));
    PrintSystemState();

    EX_CHECK(EXTI_ClearPending(0U));
    EX_CHECK(EXTI_ClearPending(1U));
    EX_CHECK(EXTI_LineConfig(0U, EXTI_TRIGGER_NONE, EXTI_MODE_INTERRUPT));
    EX_CHECK(EXTI_LineConfig(1U, EXTI_TRIGGER_NONE, EXTI_MODE_INTERRUPT));
    EX_CHECK(NVIC_ClearPending(EXTI0_1_IRQn));
    EX_CHECK(NVIC_SetIrqPriority(EXTI0_1_IRQn, 2U));
    EX_CHECK(NVIC_Enable(EXTI0_1_IRQn));

    for (round = 0U; round < 3U; round++)
    {
        if (round == 0U)
        {
            Ex_Print("software trigger EXTI0\r\n");
            EX_CHECK(EXTI_SoftwareTrigger(0U));
        }
        else if (round == 1U)
        {
            Ex_Print("software trigger EXTI1\r\n");
            EX_CHECK(EXTI_SoftwareTrigger(1U));
        }
        else
        {
            /* Masked: both become pending before the handler runs once. */
            Ex_Print("software trigger EXTI0 and EXTI1 with interrupts masked\r\n");
            __disable_irq();
            EX_CHECK(EXTI_SoftwareTrigger(0U));
            EX_CHECK(EXTI_SoftwareTrigger(1U));
            __enable_irq();
        }
        Ex_DelayMs(10U);
        while ((shown < g_entries) && (shown < LOG_SIZE))
        {
            PrintEntry(shown, g_log[shown]);
            shown++;
        }
    }
    Ex_Print((g_entries == 3U) ? "3 handler entries: OK\r\n" : "unexpected entry count\r\n");

    for (;;)
    {
        Ex_LedToggle(); /* slow blink = OK, fast blink = unexpected count */
        Ex_DelayMs((g_entries == 3U) ? 1000U : 100U);
    }
}
