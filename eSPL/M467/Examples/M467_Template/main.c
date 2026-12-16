/*
 * M467_Template - bench bring-up template for NuMaker-M467HJ (M467HJHAN).
 *
 * Purpose: prove the toolchain, the Nu-Link2 download path and the VCOM
 * console (UART0 PB12/PB13 -> Nu-Link2-Me VCOM, ICESW2 pins 1 and 2 ON).
 * Uses the patched Nuvoton M460 BSP v3.00.005 drivers in eSPL/M467/BSP.
 *
 * Clock: HXT 12 MHz -> PLL -> HCLK 200 MHz, PCLK0/1 = HCLK/2.
 * UART0 clock: HIRC 12 MHz, 115200 8N1.
 * LEDs: PH4 red, PH5 yellow, PH6 green (UM_NuMaker-M467HJ 3.8).
 *
 * Output once at start: banner, PDID, reset source, clock values.
 * Then every 500 ms: LED step and a counter line.
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdio.h>
#include "NuMicro.h"

#define TICK_HZ        1000U
#define STEP_MS        500U

static volatile uint32_t s_ticks;

void SysTick_Handler(void)
{
    s_ticks++;
}

static void sys_init(void)
{
    /* HXT is the PLL reference; wait for it before switching HCLK. */
    CLK_EnableXtalRC(CLK_PWRCTL_HXTEN_Msk);
    (void)CLK_WaitClockReady(CLK_STATUS_HXTSTB_Msk);

    /* APB dividers before raising HCLK: APB limit is below 200 MHz. */
    CLK->PCLKDIV = (CLK_PCLKDIV_APB0DIV_DIV2 | CLK_PCLKDIV_APB1DIV_DIV2);
    (void)CLK_SetCoreClock(200000000UL);

    CLK_EnableModuleClock(UART0_MODULE);
    CLK_SetModuleClock(UART0_MODULE, CLK_CLKSEL1_UART0SEL_HIRC, CLK_CLKDIV0_UART0(1));
    CLK_EnableModuleClock(GPH_MODULE);

    SET_UART0_RXD_PB12();
    SET_UART0_TXD_PB13();
}

static void led_init(void)
{
    GPIO_SetMode(PH, BIT4 | BIT5 | BIT6, GPIO_MODE_OUTPUT);
    PH4 = 1U;
    PH5 = 1U;
    PH6 = 1U;
}

static void led_step(uint32_t step)
{
    uint32_t idx = step % 3U;

    /* Board LEDs are driven low to light (one LED on at a time). */
    PH4 = (idx == 0U) ? 0U : 1U;
    PH5 = (idx == 1U) ? 0U : 1U;
    PH6 = (idx == 2U) ? 0U : 1U;
}

int main(void)
{
    uint32_t rst;
    uint32_t next;
    uint32_t step = 0U;

    SYS_UnlockReg();
    sys_init();
    /* Reset source is read before clearing; flags stay visible in the log. */
    rst = SYS->RSTSTS;
    SYS->RSTSTS = rst;
    SYS_LockReg();

    UART_Open(UART0, 115200U);
    led_init();
    (void)SysTick_Config(SystemCoreClock / TICK_HZ);

    printf("\r\nM467_Template (BSP v3.00.005)\r\n");
    printf("PDID=0x%08lX RSTSTS=0x%08lX\r\n", (unsigned long)SYS->PDID, (unsigned long)rst);
    printf("HCLK=%lu HXT=%lu PCLK0=%lu\r\n", (unsigned long)SystemCoreClock,
           (unsigned long)CLK_GetHXTFreq(), (unsigned long)CLK_GetPCLK0Freq());

    next = s_ticks + STEP_MS;
    for (;;)
    {
        if ((int32_t)(s_ticks - next) >= 0)
        {
            next += STEP_MS;
            led_step(step);
            printf("tick %lu\r\n", (unsigned long)step);
            step++;
        }
    }
}
