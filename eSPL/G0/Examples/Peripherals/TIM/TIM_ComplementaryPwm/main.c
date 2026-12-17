/* SPDX-License-Identifier: MIT */
/* TIM_ComplementaryPwm: TIM1 drives one half bridge: CH1 on PA8 and CH1N on PA7, 20 kHz, 30 %
 * duty, 500 ns dead time between the two edges, break input BKIN on PA6 (active low).
 * Pull PA6 to GND: the hardware clears MOE at once and both outputs go to their idle level (low);
 * the console reports the break. Remove the wire and press B1 to re-enable the outputs.
 * Timer clock 16 MHz, PSC 0, ARR 799 -> 20 kHz; CCR1 240 -> 30 %; DTG from TIM_DeadTimeToDtg.
 * Shows: the BDTR order (TIM_BreakDeadTimeInit is the first BDTR write; LOCK level 1 then freezes
 * dead time and break settings until reset; TIM_MainOutputEnable afterwards); OSSI / OSSR = 1
 * keep the outputs driven at the idle level while MOE = 0; AOE = 0, so the restart after a break
 * is an explicit decision: clear BIF, then TIM_MainOutputEnable, which returns SPL_ERR_HW while
 * the break input is still active (reported, never retried silently). */
#include "ex_board.h"

#define PWM_HZ 20000UL
#define DUTY_PERMILLE 300U
#define DEAD_TIME_NS 500U

static void PinsInit(void)
{
    GPIO_InitTypeDef pin;

    EX_CHECK(RCC_GpioClockEnable(GPIOA));
    GPIO_StructInit(&pin);
    pin.pins = (1UL << 8U) | (1UL << 7U); /* PA8 = TIM1_CH1, PA7 = TIM1_CH1N (AF2) */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_HIGH;
    pin.pull = (uint32_t)GPIO_PULL_DOWN; /* gate drivers off while the timer does not drive */
    pin.alternate = 2U;
    EX_CHECK(GPIO_Init(GPIOA, &pin));

    GPIO_StructInit(&pin);
    pin.pins = 1UL << 6U; /* PA6 = TIM1_BKIN (AF2) */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_LOW;
    pin.pull = (uint32_t)GPIO_PULL_UP; /* break inactive (high) without a wire */
    pin.alternate = 2U;
    EX_CHECK(GPIO_Init(GPIOA, &pin));
}

static void BridgeInit(uint32_t tim_hz)
{
    TIM_BaseInitTypeDef base;
    TIM_OCInitTypeDef oc;
    TIM_BreakDeadTimeInitTypeDef bdt;
    uint8_t dtg = 0U;
    uint8_t lock = 0U;
    uint32_t arr = (tim_hz / PWM_HZ) - 1U;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_TIM1));
    base.prescaler = 0U;
    base.period = arr;
    base.auto_reload_preload = 1U;
    EX_CHECK(TIM_BaseInit(TIM1, &base));

    oc.mode = (uint32_t)TIM_OC_PWM1;
    oc.compare = ((arr + 1U) * DUTY_PERMILLE) / 1000U;
    oc.inverted = 0U;
    oc.preload = 1U;
    EX_CHECK(TIM_OutputCompareInit(TIM1, 1U, &oc));
    EX_CHECK(TIM_ComplementaryOutputInit(TIM1, 1U, 0U));

    /* CKD = 0: tDTS = timer clock. */
    EX_CHECK(TIM_DeadTimeToDtg(tim_hz, DEAD_TIME_NS, &dtg));
    bdt.dead_time = dtg;
    bdt.lock_level = 1U;     /* DTG, BKE, BKP, AOE, BKF frozen until reset */
    bdt.off_state_run = 1U;  /* OSSR */
    bdt.off_state_idle = 1U; /* OSSI: idle level driven while MOE = 0 */
    bdt.auto_output_enable = 0U;
    bdt.break_enable = 1U;
    bdt.break_active_high = 0U; /* BKIN active low */
    bdt.break_filter = 2U;      /* 4 samples at the timer clock: ignores short spikes */
    bdt.break2_enable = 0U;
    bdt.break2_active_high = 0U;
    bdt.break2_filter = 0U;
    EX_CHECK(TIM_BreakDeadTimeInit(TIM1, &bdt)); /* first BDTR write after reset */
    EX_CHECK(TIM_GetLockLevel(TIM1, &lock));

    EX_CHECK(TIM_ChannelEnable(TIM1, 1U, 1U));
    EX_CHECK(TIM_ComplementaryEnable(TIM1, 1U, 1U)); /* refused while DTG = 0 */
    EX_CHECK(TIM_GenerateUpdate(TIM1));
    EX_CHECK(TIM_Enable(TIM1, 1U));

    Ex_Print("ARR ");
    Ex_PrintU32(arr);
    Ex_Print(", CCR1 ");
    Ex_PrintU32(oc.compare);
    Ex_Print(", DTG ");
    Ex_PrintU32(dtg);
    Ex_Print(", LOCK ");
    Ex_PrintU32(lock);
    Ex_Print("\r\n");
}

/* Clears BIF and sets MOE. 1 = outputs on; 0 = break input still active. */
static uint8_t OutputsOn(void)
{
    SPL_Status status;

    EX_CHECK(TIM_ClearFlags(TIM1, TIM_FLAG_BREAK)); /* BIF stays set while BKIN is low */
    status = TIM_MainOutputEnable(TIM1, 1U);
    if (status == SPL_OK)
    {
        Ex_Print("outputs ON (MOE = 1)\r\n");
        return 1U;
    }
    if ((status == SPL_ERR_HW) || (status == SPL_BUSY))
    {
        Ex_Print("break input still active: remove the wire from PA6, press B1 again\r\n");
        return 0U;
    }
    Ex_Fatal(status, (uint32_t)__LINE__);
    return 0U;
}

int main(void)
{
    RCC_ClocksTypeDef clocks;
    uint8_t running;
    uint8_t was_pressed = 0U;

    Ex_Init();
    Ex_Print("\r\nTIM_ComplementaryPwm: TIM1 CH1 PA8 / CH1N PA7, 20 kHz, dead time 500 ns, "
             "BKIN PA6\r\n");
    EX_CHECK(RCC_GetClocks(0U, &clocks));
    PinsInit();
    BridgeInit(clocks.tim_pclk_hz);
    running = OutputsOn();

    for (;;)
    {
        uint32_t flags = 0U;
        uint8_t pressed = Ex_ButtonPressed();

        EX_CHECK(TIM_GetFlags(TIM1, &flags));
        if ((running != 0U) && ((flags & TIM_FLAG_BREAK) != 0U))
        {
            /* The hardware has already cleared MOE; this only reports it. */
            running = 0U;
            Ex_Print("BREAK: outputs at idle level (MOE = 0); press B1 to restart\r\n");
        }
        if ((running == 0U) && (pressed != 0U) && (was_pressed == 0U))
        {
            running = OutputsOn();
        }
        was_pressed = pressed;
        Ex_Led(running);
        Ex_DelayMs(20U);
    }
}
