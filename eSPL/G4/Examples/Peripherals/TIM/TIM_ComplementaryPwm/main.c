/* SPDX-License-Identifier: MIT */
/* TIM_ComplementaryPwm: TIM1 drives one half bridge: CH1 on PA8 and CH1N on PA7, 20 kHz, 30 %
 * duty, 500 ns dead time on both edges, break input BKIN on PA6 (active low).
 * Pull PA6 to GND: the hardware clears MOE at once and both outputs go to their idle level (low);
 * the console reports the break. Remove the wire and press B1 to re-enable the outputs.
 *   Timer clock = APB2 timer clock, 16 MHz after reset: PSC 0, ARR 799 -> 16 MHz / 800 = 20 kHz;
 *   CCR1 240 -> CH1 high 240 / 800 = 30 % (minus the dead time at its rising edge).
 *   CKD = 0, so tDTS = timer clock: 500 ns = 8 ticks -> DTG 8 (TIM_DeadTimeToDtg, rounded up).
 * Shows:
 *   - TIM1 is reset through RCC first: BDTR.LOCK is write-once after a reset and only a reset
 *     clears it (a debugger reload without reset would otherwise find LOCK already frozen).
 *   - TIM_BreakDeadTimeInit is the FIRST BDTR write after that reset (any BDTR write, also
 *     TIM_MainOutputEnable, freezes LOCK); LOCK level 1 then freezes DTG, BKE, BKP, BKF and AOE
 *     until the next reset; TIM_GetLockLevel confirms it.
 *   - OSSI = OSSR = 1: while MOE = 0 the timer keeps driving both outputs at the idle level
 *     (OIS1 = OIS1N = 0, reset value: low), instead of releasing them to the GPIO.
 *   - TIM_ComplementaryEnable refuses CH1N while DTG = 0 (no dead time = shoot-through).
 *   - AOE = 0: the restart after a break is an explicit decision. BIF stays set while BKIN is
 *     low; TIM_MainOutputEnable returns SPL_ERR_HW while a break flag is set or MOE does not
 *     latch (break input still active). The example reports it and waits for the next B1 press;
 *     it never retries silently. The MOE read-back covers the write latency measured on silicon
 *     (MOE visible on the 2nd read, T36 D1).
 *   - TIM1_AF1.BKINE (BKIN pin as break source) is 1 after reset; the driver does not touch the
 *     TIMx_AF1 / AF2 break source registers, so the reset routing (pin only) is used. */
#include "ex_board.h"

#define PWM_HZ 20000UL
#define DUTY_PERMILLE 300U
#define DEAD_TIME_NS 500U
#define TIM1_AF 6U /* PA6 TIM1_BKIN, PA7 TIM1_CH1N, PA8 TIM1_CH1 (DS12589 AF table) */

static void PinsInit(void)
{
    GPIO_InitTypeDef pin;

    EX_CHECK(RCC_GpioClockEnable(GPIOA));
    GPIO_StructInit(&pin);
    pin.pins = (1UL << 8U) | (1UL << 7U); /* PA8 = TIM1_CH1, PA7 = TIM1_CH1N */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_HIGH;
    pin.pull = (uint32_t)GPIO_PULL_DOWN; /* gate drivers off while the timer does not drive */
    pin.alternate = TIM1_AF;
    EX_CHECK(GPIO_Init(GPIOA, &pin));

    GPIO_StructInit(&pin);
    pin.pins = 1UL << 6U; /* PA6 = TIM1_BKIN */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_LOW;
    pin.pull = (uint32_t)GPIO_PULL_UP; /* break inactive (high) without a wire */
    pin.alternate = TIM1_AF;
    EX_CHECK(GPIO_Init(GPIOA, &pin));
}

static void BridgeInit(uint32_t tim_hz)
{
    TIM_BaseInitTypeDef base;
    TIM_CounterInitTypeDef counter;
    TIM_OCInitTypeDef oc;
    TIM_BreakDeadTimeInitTypeDef bdt;
    uint8_t dtg = 0U;
    uint8_t lock = 0U;
    uint32_t arr = (tim_hz / PWM_HZ) - 1U;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_TIM1));
    EX_CHECK(RCC_AssertPeriphReset(RCC_PERIPH_TIM1)); /* fresh BDTR: LOCK writable again */
    EX_CHECK(RCC_ReleasePeriphReset(RCC_PERIPH_TIM1));

    /* 1. BDTR first. CKD = 0 (TIM_CounterInit below): tDTS = timer clock. */
    EX_CHECK(TIM_DeadTimeToDtg(tim_hz, DEAD_TIME_NS, &dtg));
    bdt.dead_time = dtg;
    bdt.lock_level = 1U;     /* DTG, BKE, BKP, BKF, AOE frozen until reset */
    bdt.off_state_run = 1U;  /* OSSR */
    bdt.off_state_idle = 1U; /* OSSI: idle level driven while MOE = 0 */
    bdt.auto_output_enable = 0U;
    bdt.break_enable = 1U;
    bdt.break_active_high = 0U; /* BKIN active low */
    bdt.break_filter = 2U;      /* fCK_INT, N = 4: ignores spikes shorter than 4 timer clocks */
    bdt.break2_enable = 0U;
    bdt.break2_active_high = 0U;
    bdt.break2_filter = 0U;
    EX_CHECK(TIM_BreakDeadTimeInit(TIM1, &bdt));
    EX_CHECK(TIM_GetLockLevel(TIM1, &lock));

    /* 2. Time base and channel 1 / 1N with the counter stopped and the channels disabled. */
    base.prescaler = 0U;
    base.period = arr;
    base.auto_reload_preload = 1U;
    EX_CHECK(TIM_BaseInit(TIM1, &base));
    counter.mode = (uint32_t)TIM_COUNTER_UP;
    counter.clock_division = 0U; /* tDTS = timer clock, as assumed for the DTG above */
    counter.one_pulse = 0U;
    counter.uif_remap = 0U;
    EX_CHECK(TIM_CounterInit(TIM1, &counter));
    oc.mode = (uint32_t)TIM_OC_PWM1;
    oc.compare = ((arr + 1U) * DUTY_PERMILLE) / 1000U;
    oc.inverted = 0U;
    oc.preload = 1U;
    EX_CHECK(TIM_OutputCompareInit(TIM1, 1U, &oc));
    EX_CHECK(TIM_ComplementaryOutputInit(TIM1, 1U, 0U));
    EX_CHECK(TIM_GenerateUpdate(TIM1)); /* loads ARR / CCR1 preload */
    EX_CHECK(TIM_ChannelEnable(TIM1, 1U, 1U));
    EX_CHECK(TIM_ComplementaryEnable(TIM1, 1U, 1U)); /* refused while DTG = 0 */
    /* The UG above set UIF; no update interrupt is used here, so it is only cleared for a clean
     * flag view in TIM_GetFlags. */
    EX_CHECK(TIM_ClearUpdate(TIM1));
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

/* Clears BIF and sets MOE. 1 = outputs on; 0 = break still active (reported). */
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
        /* ERR_HW: BIF still set or MOE not latched; BUSY: break re-arm (BKDSRM) in progress. */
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
    EX_CHECK(RCC_GetClocks(EX_HSE_HZ, &clocks));
    PinsInit();
    BridgeInit(clocks.tim_apb2_hz);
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
        Ex_DelayMs(20U); /* sampling period = debounce time of B1 */
    }
}
