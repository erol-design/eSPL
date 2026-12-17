/* SPDX-License-Identifier: MIT */
/* RCC_ClockSwitch: moves the system clock from HSI16 (16 MHz, reset clock) to the PLL at 170 MHz
 * in Range 1 boost and back, and repeats every 10 s. At each step a busy loop counts for 100 ms,
 * so the console shows the CPU speed ratio next to the clock values.
 *
 *   PLL from HSI16: 16 MHz / M 4 = 4 MHz VCO input (2.66..16 MHz), x N 85 = 340 MHz VCO
 *   (96..344 MHz), / R 2 = 170 MHz PLLRCLK. No crystal needed.
 *   Flash: 170 MHz in Range 1 boost needs 4 wait states (RM0440 Table 9, FLASH_CalcLatency);
 *   16 MHz in Range 1 normal needs 0.
 *
 * Up (RM0440 6.1.5 / 7.2.7 / 3.3.4, Docs/v0.11_RCC_CONTRACT.md section 3):
 *   AHB /2 -> Range 1 boost (poll VOSF) -> wait states for 170 MHz -> PLL config, enable, poll
 *   -> switch, poll SWS -> wait >= 1 us at HCLK 85 MHz -> AHB /1.
 * Down (contract section 3, "going down" and "boost -> normal"):
 *   AHB /2 -> switch to HSI16, poll SWS -> wait >= 1 us -> AHB /1 -> Range 1 normal (poll VOSF)
 *   -> wait states lowered -> PLL off, poll until PLLRDY = 0.
 * AHB /2 around every switch keeps the HCLK step below a factor of two (current step on the
 * regulator); the wait states are raised before HCLK rises and lowered only after it fell.
 *
 * Shows: no driver call waits - each start is followed by a bounded poll; every clock-derived
 * setting is the application's after a change (CCL-2 CLK-06): SystemCoreClockUpdate and the
 * SysTick reload (NVIC_SysTickStop, then NVIC_SysTickConfig: the driver refuses to reprogram a
 * running SysTick) after every HCLK change, including the intermediate /2 steps. The console
 * LPUART1 runs on the HSI16 kernel clock and keeps 115200 baud at every step. RCC_GetPllReady
 * reports STATE once PLLON = 0 and PLLRDY = 0: that is the "PLL is off" end of the poll.
 * The flash latency is printed from the value this program set: the FLASH driver has no read
 * API for ACR.LATENCY. */
#include "ex_board.h"

#define PLL_HZ 170000000UL
#define SWITCH_POLL_MS 10U
#define MEASURE_MS 100U

static uint32_t g_latency; /* last value given to FLASH_SetLatency (no read-back API) */

/* SysTick 1 ms from the current HCLK (SystemCoreClock recomputed from the RCC registers). */
static void RestartTick(void)
{
    SystemCoreClockUpdate();
    EX_CHECK(NVIC_SysTickStop());
    EX_CHECK(NVIC_SysTickConfig((SystemCoreClock / 1000U) - 1U, NVIC_SYSTICK_CLK_HCLK, 1U));
}

static void SetLatency(uint32_t hclk_hz, FLASH_RangeTypeDef range)
{
    uint32_t ws = 0U;

    EX_CHECK(FLASH_CalcLatency(hclk_hz, range, &ws));
    EX_CHECK(FLASH_SetLatency(ws)); /* read back by the driver (ERR_HW on mismatch) */
    g_latency = ws;
}

/* Switch request plus a bounded poll of the switch status (SWS). */
static void SwitchTo(RCC_SysclkTypeDef target)
{
    RCC_SysclkTypeDef source = RCC_SYSCLK_HSI16;
    uint32_t t0;

    EX_CHECK(RCC_SetSysclkSource(target));
    t0 = Ex_Millis();
    EX_CHECK(RCC_GetSysclkSource(&source));
    while (source != target)
    {
        if (Ex_Expired(t0, SWITCH_POLL_MS) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
        EX_CHECK(RCC_GetSysclkSource(&source));
    }
}

/* Busy-loop passes in MEASURE_MS: proportional to the CPU speed (flash wait states and the
 * ART cache included). */
static uint32_t Measure(void)
{
    volatile uint32_t passes = 0U;
    uint32_t t0 = Ex_Millis();

    while (Ex_Expired(t0, MEASURE_MS) == 0U)
    {
        passes++;
    }
    return passes;
}

static void Report(const char *step)
{
    RCC_ClocksTypeDef clk;
    RCC_SysclkTypeDef source = RCC_SYSCLK_HSI16;
    uint32_t passes = Measure();

    EX_CHECK(RCC_GetSysclkSource(&source));
    EX_CHECK(RCC_GetClocks(0U, &clk)); /* hse_hz = 0: HSE is not used here */
    Ex_Print(step);
    Ex_Print((source == RCC_SYSCLK_PLL) ? ": PLL" : ": HSI16");
    Ex_Print(", SYSCLK ");
    Ex_PrintU32(clk.sysclk_hz);
    Ex_Print(" Hz, HCLK ");
    Ex_PrintU32(clk.hclk_hz);
    Ex_Print(" Hz, ");
    Ex_PrintU32(g_latency);
    Ex_Print(" WS, loop ");
    Ex_PrintU32(passes);
    Ex_Print(" / 100 ms\r\n");
    if (clk.hclk_hz != SystemCoreClock)
    {
        Ex_Fatal(SPL_ERR_STATE, (uint32_t)__LINE__); /* SysTick would run at the wrong rate */
    }
}

static void UpTo170MHz(void)
{
    RCC_PllConfigTypeDef pll;
    uint8_t ready = 0U;

    EX_CHECK(RCC_SetAhbPrescaler(2U)); /* HCLK 8 MHz now */
    RestartTick();

    EX_CHECK(PWR_StartVoltageScaling(PWR_RANGE1_BOOST));
    EX_WAIT_FLAG(PWR_GetVoltageScalingStatus(&ready), ready, 10U);
    SetLatency(PLL_HZ, FLASH_RANGE1_BOOST); /* before HCLK rises */

    pll.source = (uint32_t)RCC_PLLSRC_HSI16;
    pll.m = 4U;  /* 4 MHz VCO input */
    pll.n = 85U; /* 340 MHz VCO */
    pll.p = 2U;
    pll.q = 2U;
    pll.r = 2U; /* 170 MHz */
    pll.p_enable = 0U;
    pll.q_enable = 0U;
    pll.r_enable = 1U; /* PLLRCLK feeds SYSCLK */
    pll.reserved = 0U;
    EX_CHECK(RCC_ConfigPll(&pll, 0U)); /* PLLON must be 0: the down step switched it off */
    EX_CHECK(RCC_EnablePll());
    EX_WAIT_FLAG(RCC_GetPllReady(&ready), ready, 10U);

    SwitchTo(RCC_SYSCLK_PLL); /* HCLK 85 MHz */
    RestartTick();
    Ex_DelayMs(1U); /* >= 1 us at 85 MHz before HCLK = 170 MHz (RM0440 7.2.7) */
    EX_CHECK(RCC_SetAhbPrescaler(1U));
    EX_CHECK(RCC_SetApbPrescalers(1U, 1U)); /* PCLK1 = PCLK2 = 170 MHz (maximum) */
    RestartTick();
}

static void DownToHsi16(void)
{
    SPL_Status st;
    uint8_t ready = 1U;
    uint32_t t0;

    EX_CHECK(RCC_SetAhbPrescaler(2U)); /* HCLK 85 MHz */
    RestartTick();
    SwitchTo(RCC_SYSCLK_HSI16); /* HCLK 8 MHz */
    RestartTick();
    Ex_DelayMs(1U);                    /* >= 1 us before the final prescaler */
    EX_CHECK(RCC_SetAhbPrescaler(1U)); /* HCLK 16 MHz */
    RestartTick();

    /* Boost -> normal: R1MODE first, then fewer wait states (contract section 3 ordering). */
    EX_CHECK(PWR_StartVoltageScaling(PWR_RANGE1_NORMAL));
    EX_WAIT_FLAG(PWR_GetVoltageScalingStatus(&ready), ready, 10U);
    SetLatency(RCC_HSI16_HZ, FLASH_RANGE1_NORMAL); /* only after HCLK fell */

    /* PLL off. GetPllReady: OK with ready = 1 while PLLRDY falls, STATE once it is 0. */
    EX_CHECK(RCC_DisablePll());
    t0 = Ex_Millis();
    st = RCC_GetPllReady(&ready);
    while ((st == SPL_OK) && (ready != 0U))
    {
        if (Ex_Expired(t0, SWITCH_POLL_MS) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
        st = RCC_GetPllReady(&ready);
    }
    if (st != SPL_ERR_STATE)
    {
        Ex_Fatal(st, (uint32_t)__LINE__);
    }
}

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nRCC_ClockSwitch: HSI16 16 MHz <-> PLL 170 MHz (Range 1 boost)\r\n");

    /* PWR registers need their APB clock (PWR driver caller duty). */
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_PWR));
    EX_CHECK(FLASH_ConfigAccelerator(1U, 1U, 1U)); /* prefetch, I-cache, D-cache */
    SetLatency(RCC_HSI16_HZ, FLASH_RANGE1_NORMAL); /* reset state: Range 1 normal */
    RestartTick();

    for (;;)
    {
        Report("HSI16  ");
        UpTo170MHz();
        Report("PLL    ");
        Ex_LedToggle();
        DownToHsi16();
        Report("back   ");
        Ex_LedToggle();
        Ex_Print("next round in 10 s\r\n\r\n");
        Ex_DelayMs(10000U);
    }
}
