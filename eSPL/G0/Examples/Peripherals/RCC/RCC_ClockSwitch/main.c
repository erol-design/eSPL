/* SPDX-License-Identifier: MIT */
/* RCC_ClockSwitch: walks the system clock through four sources and prints the result of each
 * step, then repeats every 10 s:
 *
 *   1. HSISYS = HSI16 / 1   16 MHz (reset clock)
 *   2. HSISYS = HSI16 / 4    4 MHz (HSIDIV changed while HSISYS is SYSCLK: immediate)
 *   3. PLLR                 64 MHz (HSI16 / M 1 x N 8 / R 2, flash latency raised first)
 *   4. LSI                  32 kHz nominal (only where USART2 has a kernel clock selector)
 *   back to HSI16 / 1 after each step, with the flash latency lowered only after the drop.
 *
 * Shows: the order every switch needs (latency before a rise, after a drop; switch request then
 * a bounded poll of RCC_GetSysclkSource; no driver waits), and that every clock-derived setting is
 * the application's: SystemCoreClockUpdate, the SysTick reload (NVIC_SysTickStop /
 * NVIC_SysTickConfig) and the console baud rate. The console USART2 is moved to the HSI16 kernel
 * clock (RCC_SetKernelClock, USART disabled meanwhile: caller duty) so it keeps 115200 baud also
 * when SYSCLK is 32 kHz. At LSI the 1 ms SysTick is stopped: a tick every 32 CPU cycles would
 * leave no time for the program; the LSI step therefore counts poll passes instead of
 * milliseconds. On SKUs whose USART2 has no selector (G030/G031/G041/G05x/G061) the console follows
 * PCLK and the LSI step is skipped. */
#include "ex_board.h"

#define PLL_HZ 64000000UL
#define SWITCH_POLL_MS 10U
/* Poll bound in passes (one pass >= ~25 CPU cycles): >= ~1.5 ms even at 16 MHz, about 1 s at
 * 32 kHz; a switch takes a few cycles of the slower clock (~0.1 ms with LSI). */
#define LSI_SWITCH_PASSES 1000UL
#define LSI_BLINK_LOOPS 400UL /* busy-loop passes per LED toggle at 32 kHz */

#if defined(RCC_CCIPR_USART2SEL)
#define CONSOLE_ON_HSI16 1U
#else
#define CONSOLE_ON_HSI16 0U
#endif

static const char *SourceName(RCC_SysclkTypeDef source)
{
    const char *name = "?";

    switch (source)
    {
    case RCC_SYSCLK_HSISYS:
        name = "HSISYS";
        break;
    case RCC_SYSCLK_HSE:
        name = "HSE";
        break;
    case RCC_SYSCLK_PLLR:
        name = "PLLR";
        break;
    case RCC_SYSCLK_LSI:
        name = "LSI";
        break;
    case RCC_SYSCLK_LSE:
        name = "LSE";
        break;
    default:
        break;
    }
    return name;
}

/* SysTick 1 ms from the current HCLK. The driver refuses to reprogram a running SysTick (its
 * owner may be an RTOS): stop it first. */
static void RestartTick(void)
{
    SystemCoreClockUpdate();
    EX_CHECK(NVIC_SysTickStop());
    EX_CHECK(NVIC_SysTickConfig((SystemCoreClock / 1000U) - 1U, NVIC_SYSTICK_CLK_HCLK, 1U));
}

static void PrintClocks(const char *step)
{
    RCC_ClocksTypeDef clk;
    RCC_SysclkTypeDef source = RCC_SYSCLK_HSISYS;
    uint32_t latency = 0U;

    EX_CHECK(RCC_GetSysclkSource(&source));
    EX_CHECK(RCC_GetClocks(0U, &clk)); /* hse_hz = 0: no HSE crystal on the board */
    EX_CHECK(FLASH_GetLatency(&latency));
    Ex_Print(step);
    Ex_Print(": ");
    Ex_Print(SourceName(source));
    Ex_Print(", SYSCLK ");
    Ex_PrintU32(clk.sysclk_hz);
    Ex_Print(" Hz, SystemCoreClock ");
    Ex_PrintU32(SystemCoreClock);
    Ex_Print(" Hz, latency ");
    Ex_PrintU32(latency);
    Ex_Print(" WS\r\n");
}

/* Switch request plus a bounded poll of the switch status (SWS). */
static void SwitchTo(RCC_SysclkTypeDef target)
{
    RCC_SysclkTypeDef source = RCC_SYSCLK_HSISYS;
    uint32_t t0;

    EX_CHECK(RCC_SetSysclkSource(target, 0U));
    t0 = Ex_Millis();
    do
    {
        EX_CHECK(RCC_GetSysclkSource(&source));
        if (Ex_Expired(t0, SWITCH_POLL_MS) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
    } while (source != target);
}

/* Back to HSI16 / 1 from any source: switch first, latency down afterwards (RM0444 3.3.4). */
static void BackToHsi16(void)
{
    uint32_t latency = 0U;

    EX_CHECK(RCC_SetHsiDiv(1U));
    SwitchTo(RCC_SYSCLK_HSISYS);
    EX_CHECK(FLASH_CalcLatency(RCC_HSI16_HZ, FLASH_RANGE1, &latency));
    EX_CHECK(FLASH_SetLatency(latency));
    RestartTick();
    Ex_ConsoleInit(); /* new PCLK -> new BRR (no-op change when the console runs on HSI16) */
}

static void Blink(uint32_t times)
{
    uint32_t i;

    for (i = 0U; i < (2U * times); i++)
    {
        Ex_LedToggle();
        Ex_DelayMs(150U); /* same visible rate at every clock: the tick was recomputed */
    }
}

static void StepHsiDiv4(void)
{
    /* HSISYS is SYSCLK: the new divider applies at once, no poll. Lower HCLK: the latency may
     * stay as it is (0 WS at 16 MHz already). */
    EX_CHECK(RCC_SetHsiDiv(4U));
    RestartTick();
    Ex_ConsoleInit();
    PrintClocks("HSI16 / 4");
    Blink(3U);
    BackToHsi16();
}

static void StepPll(void)
{
    RCC_PllConfigTypeDef pll;
    uint32_t latency = 0U;
    uint8_t ready = 0U;

    /* PLLON must be 0 for RCC_ConfigPll: the previous round left it running. */
    EX_CHECK(RCC_DisablePll());
    pll.source = (uint32_t)RCC_PLLSRC_HSI16;
    pll.m = 1U;
    pll.n = 8U;
    pll.p = 2U;
    pll.q = 2U;
    pll.r = 2U;
    pll.outputs = RCC_PLL_OUT_R;
    EX_CHECK(RCC_ConfigPll(&pll, 0U));
    EX_CHECK(RCC_EnablePll());
    EX_WAIT_FLAG(RCC_GetPllReady(&ready), ready, 10U);

    EX_CHECK(FLASH_CalcLatency(PLL_HZ, FLASH_RANGE1, &latency));
    EX_CHECK(FLASH_SetLatency(latency)); /* before the rise, else RCC_SetSysclkSource: STATE */
    SwitchTo(RCC_SYSCLK_PLLR);
    RestartTick();
    Ex_ConsoleInit();
    PrintClocks("PLLR     ");
    Blink(3U);
    BackToHsi16();
}

#if CONSOLE_ON_HSI16 != 0U
static void StepLsi(void)
{
    RCC_SysclkTypeDef source = RCC_SYSCLK_HSISYS;
    uint8_t ready = 0U;
    uint32_t passes = 0U;
    uint32_t i;
    volatile uint32_t spin;

    EX_CHECK(RCC_StartOsc(RCC_OSC_LSI));
    EX_WAIT_FLAG(RCC_GetOscReady(RCC_OSC_LSI, &ready), ready, 5U);

    /* From here until the return to HSI16 Ex_Millis does not advance: no EX_WAIT, no
     * Ex_DelayMs. The console still works (kernel clock HSI16). */
    EX_CHECK(NVIC_SysTickStop());
    EX_CHECK(RCC_SetSysclkSource(RCC_SYSCLK_LSI, 0U));
    do
    {
        EX_CHECK(RCC_GetSysclkSource(&source));
        passes++;
        if (passes > LSI_SWITCH_PASSES)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
    } while (source != RCC_SYSCLK_LSI);
    SystemCoreClockUpdate();
    PrintClocks("LSI      ");
    Ex_Print("  (SysTick stopped, LED toggles from a busy loop)\r\n");
    for (i = 0U; i < 6U; i++)
    {
        Ex_LedToggle();
        for (spin = 0U; spin < LSI_BLINK_LOOPS; spin++)
        {
        }
    }

    /* Return: switch request, pass-bounded poll (the tick is still off). */
    EX_CHECK(RCC_SetHsiDiv(1U));
    EX_CHECK(RCC_SetSysclkSource(RCC_SYSCLK_HSISYS, 0U));
    passes = 0U;
    do
    {
        EX_CHECK(RCC_GetSysclkSource(&source));
        passes++;
        if (passes > LSI_SWITCH_PASSES)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
    } while (source != RCC_SYSCLK_HSISYS);
    RestartTick();
    EX_CHECK(RCC_StopOsc(RCC_OSC_LSI));
}
#endif

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nRCC_ClockSwitch: HSI16 -> HSI16/4 -> PLL 64 MHz -> LSI\r\n");

    /* The PLL limits depend on PWR_CR1.VOS: the driver reads it, the PWR clock must be on. */
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_PWR));

#if CONSOLE_ON_HSI16 != 0U
    /* Kernel clock change only with the USART disabled (caller duty of RCC_SetKernelClock);
     * USART_Disable is BUSY until the last frame has left the line. Ex_ConsoleInit then takes
     * the new kernel clock from RCC_GetUsartKernelClock. */
    EX_WAIT(USART_Disable(EX_CONSOLE), 10U);
    EX_CHECK(RCC_SetKernelClock(RCC_KERNEL_USART2, RCC_KSRC_HSI16));
    Ex_ConsoleInit();
    Ex_Print("console USART2 now on the HSI16 kernel clock\r\n");
#else
    Ex_Print("USART2 has no kernel clock selector here: console follows PCLK, no LSI step\r\n");
#endif

    for (;;)
    {
        PrintClocks("HSI16 / 1");
        StepHsiDiv4();
        StepPll();
#if CONSOLE_ON_HSI16 != 0U
        StepLsi();
#endif
        PrintClocks("HSI16 / 1");
        Ex_Print("next round in 10 s\r\n\r\n");
        Ex_DelayMs(10000U);
    }
}
