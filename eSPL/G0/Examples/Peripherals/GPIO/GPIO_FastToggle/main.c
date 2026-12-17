/* SPDX-License-Identifier: MIT */
/* GPIO_FastToggle: toggles PA8 1000 times with the checked GPIO_Write and 1000 times with the
 * hot-path accessors GPIO_FastSet / GPIO_FastReset (Inc/stm32g0_fast.h), measures both in CPU
 * cycles with SysTick and prints cycles per high-low pair. A scope on PA8 shows the two bursts
 * (the fast one with the higher frequency); the measurement repeats every 2 s.
 *
 * Measurement: SysTick is stopped and restarted as a free-running 24-bit down counter at HCLK
 * without interrupt (NVIC_SysTickStop / NVIC_SysTickConfig), read before and after each burst;
 * an empty loop of the same length is measured too and subtracted. Interrupts are masked during
 * a burst. Afterwards the 1 ms tick of ex_board is restored. Expect the checked call to cost a
 * few times the fast one: it validates the port and the pin mask and returns a status that is
 * checked here at every call; GPIO_FastSet is one store to BSRR. The numbers depend on the check
 * level (SPL_CHECK_FAST compiles the GPIO_Write checks out), the compiler and the optimisation.
 *
 * Shows: the fast path moves the checks, it does not drop them (Docs/FAST_PATH.md): the pin mask
 * is a constant (checked at compile time with SPL_DIAG on clang), the port is a CMSIS constant
 * and was set up once with the checked GPIO_Init (caller duties Y1, Y2). The NVIC driver has no
 * SysTick value getter: SysTick->VAL is read directly (CMSIS register). */
#include "ex_board.h"

#define PIN_PORT GPIOA
#define PIN_NUMBER 8U
#define PIN_MASK ((uint16_t)(1U << PIN_NUMBER))
#define PAIRS 1000U
#define SYSTICK_MAX 0x00FFFFFFUL

typedef enum
{
    BURST_EMPTY = 0,
    BURST_CHECKED = 1,
    BURST_FAST = 2
} BurstTypeDef;

static uint32_t Burst(BurstTypeDef kind)
{
    uint32_t start;
    uint32_t end;
    uint32_t i;
    SPL_Status status = SPL_OK;

    __disable_irq();
    start = SysTick->VAL;
    if (kind == BURST_CHECKED)
    {
        for (i = 0U; i < PAIRS; i++)
        {
            status = GPIO_Write(PIN_PORT, PIN_MASK, 1U);
            if (status == SPL_OK)
            {
                status = GPIO_Write(PIN_PORT, PIN_MASK, 0U);
            }
            if (status != SPL_OK)
            {
                break;
            }
        }
    }
    else if (kind == BURST_FAST)
    {
        for (i = 0U; i < PAIRS; i++)
        {
            GPIO_FastSet(PIN_PORT, PIN_MASK);
            GPIO_FastReset(PIN_PORT, PIN_MASK);
        }
    }
    else
    {
        for (i = 0U; i < PAIRS; i++)
        {
            __NOP();
        }
    }
    end = SysTick->VAL;
    __enable_irq();
    EX_CHECK(status);                   /* reported after the burst; Ex_Fatal shows the line */
    return (start - end) & SYSTICK_MAX; /* down counter, no wrap within a burst */
}

static void Measure(void)
{
    uint32_t empty;
    uint32_t checked;
    uint32_t fast;

    /* SysTick as a cycle counter: the driver refuses a running SysTick, stop it first. */
    EX_CHECK(NVIC_SysTickStop());
    EX_CHECK(NVIC_SysTickConfig(SYSTICK_MAX, NVIC_SYSTICK_CLK_HCLK, 0U));
    __NOP(); /* first count: VAL is loaded from LOAD on the next clock */
    empty = Burst(BURST_EMPTY);
    checked = Burst(BURST_CHECKED);
    fast = Burst(BURST_FAST);
    EX_CHECK(NVIC_SysTickStop());
    EX_CHECK(NVIC_SysTickConfig((SystemCoreClock / 1000U) - 1U, NVIC_SYSTICK_CLK_HCLK, 1U));

    Ex_Print("loop only    ");
    Ex_PrintU32(empty);
    Ex_Print(" cycles / 1000\r\nGPIO_Write   ");
    Ex_PrintU32((checked - empty) / PAIRS);
    Ex_Print(" cycles per pair\r\nGPIO_FastSet ");
    Ex_PrintU32((fast - empty) / PAIRS);
    Ex_Print(" cycles per pair (FastSet + FastReset)\r\n");
}

int main(void)
{
    GPIO_InitTypeDef pin;

    Ex_Init();
    Ex_Print("\r\nGPIO_FastToggle: checked GPIO_Write vs GPIO_FastSet/Reset on PA8\r\n");
    Ex_Print("SYSCLK ");
    Ex_PrintU32(SystemCoreClock);
    Ex_Print(" Hz, check level ");
    Ex_PrintU32((uint32_t)SPL_CHECK_LEVEL);
    Ex_Print("\r\n");

    /* Y1: the instance is set up once with the checked API (port clock, GPIO_Init). */
    EX_CHECK(RCC_GpioClockEnable(PIN_PORT));
    GPIO_StructInit(&pin);
    pin.pins = (uint32_t)PIN_MASK;
    pin.mode = (uint32_t)GPIO_MODE_OUTPUT;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_VERY_HIGH; /* sharp edges for the scope */
    pin.initial_level = 0U;
    EX_CHECK(GPIO_Init(PIN_PORT, &pin));

    for (;;)
    {
        Measure();
        Ex_LedToggle();
        Ex_DelayMs(2000U);
    }
}
