/* SPDX-License-Identifier: MIT */
/* GPIO_FastToggle: toggles PA8 (Arduino D7, CN9 pin 8) 1000 times with GPIO_Write and 1000
 * times with the hot-path accessors GPIO_FastSet / GPIO_FastReset (Inc/stm32g4_fast.h), measures
 * both bursts in CPU cycles with the DWT cycle counter and prints cycles per high-low pair. The
 * measurement runs first at 16 MHz (HSI16, flash 0 wait states) and then at 170 MHz (PLL from
 * the 24 MHz HSE, flash 4 wait states with prefetch and ART cache): the cycle counts stay close,
 * the toggle frequency scales with the clock. A scope on PA8 shows the two bursts (the fast one
 * with the higher frequency); the 170 MHz measurement repeats every 2 s.
 *   Toggle frequency = HCLK / (cycles per pair); e.g. 170 MHz / 4 = 42.5 MHz.
 * Measurement: DWT CYCCNT counts HCLK cycles; an empty loop of the same length is measured too
 * and subtracted. Interrupts are masked during a burst (the 1 ms tick would add its handler).
 * Expect the checked call to cost several times the fast one: it validates the port and the pin
 * mask and returns a status that is checked here at every call; GPIO_FastSet is one store to
 * BSRR, GPIO_FastReset one store to BRR. The numbers depend on the check level (SPL_CHECK_FAST
 * compiles the GPIO_Write checks out), the compiler and the optimisation.
 * Shows: the fast path moves the checks, it does not drop them (Docs/FAST_PATH.md): the pin mask
 * is a constant (checked at compile time with SPL_DIAG on clang / Keil AC6), the port is a CMSIS
 * constant and was set up once with the checked GPIO_Init (caller duties Y1, Y2 of
 * stm32g4_fast.h); stm32g4_fast.h is not part of the umbrella header and is included here.
 * DWT cycle counter: Cortex-M4 core register, no driver API (CMSIS DWT / CoreDebug used). */
#include "ex_board.h"
#include "stm32g4_fast.h"

#define PIN_PORT GPIOA
#define PIN_NUMBER 8U
#define PIN_MASK ((uint16_t)(1U << PIN_NUMBER))
#define PAIRS 1000U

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
    start = DWT->CYCCNT;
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
    end = DWT->CYCCNT;
    __enable_irq();
    EX_CHECK(status);   /* reported after the burst; Ex_Fatal shows the line */
    return end - start; /* 32-bit counter: wrap-safe for one burst */
}

static void Measure(void)
{
    uint32_t empty = Burst(BURST_EMPTY);
    uint32_t checked = Burst(BURST_CHECKED);
    uint32_t fast = Burst(BURST_FAST);
    uint32_t fast_pair = (fast - empty) / PAIRS;

    Ex_Print("HCLK ");
    Ex_PrintU32(SystemCoreClock / 1000000U);
    Ex_Print(" MHz: loop only ");
    Ex_PrintU32(empty);
    Ex_Print(" cycles / 1000, GPIO_Write ");
    Ex_PrintU32((checked - empty) / PAIRS);
    Ex_Print(" cycles per pair, GPIO_FastSet+Reset ");
    Ex_PrintU32(fast_pair);
    Ex_Print(" cycles per pair");
    if (fast_pair != 0U)
    {
        Ex_Print(" (");
        Ex_PrintU32(SystemCoreClock / fast_pair / 1000U);
        Ex_Print(" kHz)");
    }
    Ex_Print("\r\n");
}

static void CycleCounterOn(void)
{
    /* No driver API: DWT is a core debug unit. TRCENA powers DWT, then CYCCNT counts HCLK. */
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    if ((DWT->CTRL & DWT_CTRL_NOCYCCNT_Msk) != 0U)
    {
        Ex_Print("DWT has no cycle counter on this core\r\n");
        Ex_Fatal(SPL_ERR_UNSUPPORTED, (uint32_t)__LINE__);
    }
    DWT->CYCCNT = 0U;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

int main(void)
{
    GPIO_InitTypeDef pin;

    Ex_Init();
    Ex_Print("\r\nGPIO_FastToggle: checked GPIO_Write vs GPIO_FastSet/Reset on PA8\r\n");
    Ex_Print("check level ");
    Ex_PrintU32((uint32_t)SPL_CHECK_LEVEL);
    Ex_Print("\r\n");
    CycleCounterOn();

    /* Y1: the instance is set up once with the checked API (port clock, GPIO_Init). */
    EX_CHECK(RCC_GpioClockEnable(PIN_PORT));
    GPIO_StructInit(&pin);
    pin.pins = (uint32_t)PIN_MASK;
    pin.mode = (uint32_t)GPIO_MODE_OUTPUT;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_VERY_HIGH; /* sharp edges for the scope */
    pin.pull = (uint32_t)GPIO_NO_PULL;
    pin.initial_level = 0U;
    EX_CHECK(GPIO_Init(PIN_PORT, &pin));

    Measure(); /* 16 MHz, 0 wait states */
    Ex_SystemClock170MHz();

    for (;;)
    {
        Measure(); /* 170 MHz, 4 wait states + ART */
        Ex_LedToggle();
        Ex_DelayMs(2000U);
    }
}
