/* SPDX-License-Identifier: MIT */
/* TIM_OutputCompareToggle: four square waves of different frequencies from ONE free-running
 * counter: TIM3 channels 1..4 in toggle mode; after each compare match the next match is placed
 * half a period later (CCRx += half period, modulo 65536).
 *
 *   CH1  PA6 (AF2)  half period 1000 us -> 500 Hz
 *   CH2  PA7 (AF2)  half period  500 us -> 1 kHz
 *   CH3  PB0 (AF2)  half period  250 us -> 2 kHz
 *   CH4  PB1 (AF2)  half period  125 us -> 4 kHz
 *
 * Timer clock = APB1 timer clock (16 MHz after reset): PSC 15 -> 1 MHz counter, ARR 0xFFFF (free
 * running, the 16-bit compare arithmetic wraps with the counter). The CCxIF flags are polled;
 * during the first second the matches are counted and compared with the expected rate, then the
 * waves keep running without console output: a console write of several ms delays the CCR update
 * past the counter and the channel would pause for one counter wrap (65.5 ms), so after the one
 * report every next match is placed ahead of the counter again.
 * Shows: TIM_OC_TOGGLE with preload off (the new CCR acts at once), TIM_GetFlags /
 * TIM_ClearFlags per channel (the flag is cleared before the next CCR is written, so a match of
 * the new value is never cleared by mistake), TIM_SetCompare in the 16-bit counter domain. The
 * TIM driver has no capture / compare interrupt enable (only TIM_UpdateInterrupt), hence the
 * polling. ERRATA ES0431 2.8.2 (a CCR step giving matches on two consecutive counter clocks loses
 * the 2nd compare event) does not apply: the smallest step here is 125 counts. */
#include "ex_board.h"

#define COUNTER_HZ 1000000UL
#define CHANNELS 4U
/* Match count tolerance: TIM3 and SysTick run from the same clock, so only the window phase
 * (start / end inside one tick, the last polled match) differs; 4 leaves margin at CH4. */
#define MATCH_TOL 4U
#define TIM3_AF 2U /* PA6/PA7/PB0/PB1 = TIM3_CH1..CH4 (DS12589 AF table) */

static const uint32_t g_half_us[CHANNELS] = {1000U, 500U, 250U, 125U};
static const uint32_t g_flag[CHANNELS] = {TIM_FLAG_CC1, TIM_FLAG_CC2, TIM_FLAG_CC3, TIM_FLAG_CC4};

static void PinsInit(void)
{
    GPIO_InitTypeDef pin;

    EX_CHECK(RCC_GpioClockEnable(GPIOA));
    EX_CHECK(RCC_GpioClockEnable(GPIOB));
    GPIO_StructInit(&pin);
    pin.pins = (1UL << 6U) | (1UL << 7U); /* PA6 = TIM3_CH1, PA7 = TIM3_CH2 */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_LOW;
    pin.pull = (uint32_t)GPIO_NO_PULL;
    pin.alternate = TIM3_AF;
    EX_CHECK(GPIO_Init(GPIOA, &pin));
    pin.pins = (1UL << 0U) | (1UL << 1U); /* PB0 = TIM3_CH3, PB1 = TIM3_CH4 */
    EX_CHECK(GPIO_Init(GPIOB, &pin));
}

static void TogglesInit(uint32_t tim_hz)
{
    TIM_BaseInitTypeDef base;
    TIM_OCInitTypeDef oc;
    uint8_t ch;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_TIM3));
    base.prescaler = (tim_hz / COUNTER_HZ) - 1U;
    base.period = 0xFFFFU;
    base.auto_reload_preload = 0U;
    EX_CHECK(TIM_BaseInit(TIM3, &base));

    for (ch = 1U; ch <= CHANNELS; ch++)
    {
        oc.mode = (uint32_t)TIM_OC_TOGGLE;
        oc.compare = g_half_us[ch - 1U]; /* first match half a period after the start */
        oc.inverted = 0U;
        oc.preload = 0U; /* CCR written in the loop must act immediately */
        EX_CHECK(TIM_OutputCompareInit(TIM3, ch, &oc));
        EX_CHECK(TIM_ChannelEnable(TIM3, ch, 1U));
    }
    EX_CHECK(TIM_GenerateUpdate(TIM3)); /* CNT = 0, PSC loaded */
    EX_CHECK(TIM_ClearFlags(TIM3, TIM_FLAG_UPDATE | TIM_FLAG_CC1 | TIM_FLAG_CC2 | TIM_FLAG_CC3 |
                                      TIM_FLAG_CC4));
    /* TIM_Enable is done in main, aligned with a SysTick edge. */
}

/* Serves every channel whose compare matched; counts the matches. */
static void ServeMatches(uint32_t next[], uint32_t matches[])
{
    uint32_t flags = 0U;
    uint32_t i;

    EX_CHECK(TIM_GetFlags(TIM3, &flags));
    for (i = 0U; i < CHANNELS; i++)
    {
        if ((flags & g_flag[i]) != 0U)
        {
            EX_CHECK(TIM_ClearFlags(TIM3, g_flag[i]));
            next[i] = (next[i] + g_half_us[i]) & 0xFFFFU; /* counter domain: modulo ARR + 1 */
            EX_CHECK(TIM_SetCompare(TIM3, (uint8_t)(i + 1U), next[i]));
            matches[i]++;
        }
    }
}

int main(void)
{
    RCC_ClocksTypeDef clocks;
    uint32_t next[CHANNELS];
    uint32_t matches[CHANNELS] = {0U, 0U, 0U, 0U};
    uint32_t start;
    uint32_t i;
    uint8_t all_ok = 1U;

    Ex_Init();
    Ex_Print("\r\nTIM_OutputCompareToggle: TIM3 CH1..CH4 = 500 Hz, 1 kHz, 2 kHz, 4 kHz\r\n");
    EX_CHECK(RCC_GetClocks(EX_HSE_HZ, &clocks));
    PinsInit();
    for (i = 0U; i < CHANNELS; i++)
    {
        next[i] = g_half_us[i];
    }
    TogglesInit(clocks.tim_apb1_hz);

    /* Start the counter right after a SysTick edge. Ex_Expired counts whole ticks: started at a
     * random point inside a tick, the 1 s window would end up to 1 ms early, i.e. up to 8 CH4
     * toggles short of 8000 and the check would fail on a correct board. Aligned, the
     * window and the timer run have the same length (a few us apart). */
    start = Ex_Millis();
    while (Ex_Expired(start, 1U) == 0U)
    {
    }
    start = Ex_Millis();
    EX_CHECK(TIM_Enable(TIM3, 1U));
    while (Ex_Expired(start, 1000U) == 0U)
    {
        ServeMatches(next, matches);
    }

    for (i = 0U; i < CHANNELS; i++)
    {
        uint32_t expect = 1000000U / g_half_us[i]; /* matches per second */
        uint8_t ok =
            ((matches[i] + MATCH_TOL >= expect) && (matches[i] <= expect + MATCH_TOL)) ? 1U : 0U;

        if (ok == 0U)
        {
            all_ok = 0U;
        }
        Ex_Print("CH");
        Ex_PrintU32(i + 1U);
        Ex_Print(": ");
        Ex_PrintU32(matches[i]);
        Ex_Print(" toggles in 1 s -> ");
        Ex_PrintU32(matches[i] / 2U);
        Ex_Print(" Hz");
        Ex_Print((ok != 0U) ? "  OK\r\n" : "  FAILED\r\n");
    }
    Ex_Print("waves keep running, console quiet\r\n");

    /* The console has delayed the CCR updates: place every next match ahead of the counter. */
    {
        uint32_t cnt = 0U;

        EX_CHECK(TIM_GetCounter(TIM3, &cnt, (uint8_t *)0));
        for (i = 0U; i < CHANNELS; i++)
        {
            next[i] = (cnt + g_half_us[i]) & 0xFFFFU;
            EX_CHECK(TIM_SetCompare(TIM3, (uint8_t)(i + 1U), next[i]));
        }
        EX_CHECK(TIM_ClearFlags(TIM3, TIM_FLAG_CC1 | TIM_FLAG_CC2 | TIM_FLAG_CC3 | TIM_FLAG_CC4));
    }

    start = Ex_Millis();
    for (;;)
    {
        ServeMatches(next, matches);
        if (Ex_Expired(start, (all_ok != 0U) ? 1000U : 100U) != 0U)
        {
            start = Ex_Millis();
            Ex_LedToggle(); /* slow blink = rates OK, fast blink = a rate failed */
        }
    }
}
