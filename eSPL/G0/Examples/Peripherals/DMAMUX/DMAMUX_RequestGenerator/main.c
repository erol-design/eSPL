/* SPDX-License-Identifier: MIT */
/* DMAMUX_RequestGenerator: the LED breathes without the CPU. TIM14 output compare (20 Hz) is the
 * trigger of DMAMUX request generator 0; every rising edge makes the generator issue one DMA
 * request, and DMA1 channel 1 then copies the next value of a 40-entry brightness table into
 * TIM2_CCR1, the PWM duty of the LED (LD4 on PA5 = TIM2_CH1, AF2). The table is read circularly:
 * one breath every 2 s. The main loop only counts the finished table rounds and prints them.
 *   TIM14 (no pin)  16 MHz / 16000 = 1 kHz, ARR 49 -> 20 Hz, OC1 PWM1 -> DMAMUX trigger 22
 *   generator 0     trigger TIM14_OC, rising edge, 1 request per edge -> request id 1
 *   DMA1 channel 1  table -> TIM2_CCR1, memory -> peripheral, 32 bit, circular
 *   TIM2 CH1 (PA5)  16 MHz / 16 = 1 MHz, ARR 999 -> 1 kHz PWM, CCR1 0..1000 = duty in 0.1 %
 * Why a timer register and not GPIO: on STM32G0 the GPIO ports sit on the Cortex-M0+ IOPORT bus,
 * which the DMA cannot reach (RM0444 Figure 1); peripherals on AHB / APB it can.
 * Shows: DMAMUX_RequestGenConfig with the generator disabled (GNBREQ needs GE = 0), the
 * generator's request (id 1..4 = generator 0..3) routed to a DMA channel like any peripheral
 * request, DMAMUX_RequestGenEnable only after the channel is ready, a trigger from a timer with no
 * DMA request of its own (TIM14 has none), and the generator overrun flag checked
 * (DMAMUX_GetGenOverrun: a trigger came while the previous request was still pending). */
#include "ex_board.h"

#if defined(TIM2)

#define STEPS 40U
#define PWM_PERIOD 1000U
#define GEN 0U
#define REQ_GEN0 1U      /* RM0444 Table 55: dmamux_req_gen0 */
#define SIG_TIM14_OC 22U /* RM0444 Table 56 */
#define DMA_TC 0x2U      /* channel flag nibble: GIF 1, TCIF 2, HTIF 4, TEIF 8 */
#define DMA_TE 0x8U
#define DMA_CH DMA1_Channel1

static uint32_t g_table[STEPS];

static void BuildTable(void)
{
    uint32_t i;

    for (i = 0U; i < STEPS; i++)
    {
        uint32_t v = (i < (STEPS / 2U)) ? i : (STEPS - i); /* 0..20..1 */
        /* quadratic ramp: the eye sees brightness roughly logarithmically */
        g_table[i] = (v * v * PWM_PERIOD) / ((STEPS / 2U) * (STEPS / 2U));
    }
}

static void LedPwm(void)
{
    GPIO_InitTypeDef pin;
    TIM_BaseInitTypeDef base;
    TIM_OCInitTypeDef oc;

    /* PA5 from GPIO output (ex_board) to alternate function 2 = TIM2_CH1. */
    GPIO_StructInit(&pin);
    pin.pins = 1UL << EX_LED_PIN;
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_LOW;
    pin.alternate = 2U;
    EX_CHECK(GPIO_Init(EX_LED_PORT, &pin));

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_TIM2));
    base.prescaler = 15U;
    base.period = PWM_PERIOD - 1U;
    base.auto_reload_preload = 1U;
    EX_CHECK(TIM_BaseInit(TIM2, &base));
    oc.mode = (uint32_t)TIM_OC_PWM1;
    oc.compare = 0U;
    oc.inverted = 0U;
    oc.preload = 1U; /* a DMA write takes effect at the next PWM period: no glitch */
    EX_CHECK(TIM_OutputCompareInit(TIM2, 1U, &oc));
    EX_CHECK(TIM_ChannelEnable(TIM2, 1U, 1U));
    EX_CHECK(TIM_GenerateUpdate(TIM2));
    EX_CHECK(TIM_Enable(TIM2, 1U));
}

static void TriggerTimer(void)
{
    TIM_BaseInitTypeDef base;
    TIM_OCInitTypeDef oc;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_TIM14));
    base.prescaler = 15999U; /* 1 kHz counter */
    base.period = 49U;       /* 20 Hz */
    base.auto_reload_preload = 1U;
    EX_CHECK(TIM_BaseInit(TIM14, &base));
    oc.mode = (uint32_t)TIM_OC_PWM1; /* OC1REF high for CNT < 25, rises at each update */
    oc.compare = 25U;
    oc.inverted = 0U;
    oc.preload = 1U;
    EX_CHECK(TIM_OutputCompareInit(TIM14, 1U, &oc));
    EX_CHECK(TIM_ChannelEnable(TIM14, 1U, 1U)); /* no pin in AF mode: internal signal only */
    EX_CHECK(TIM_GenerateUpdate(TIM14));
}

static void DmaAndGenerator(void)
{
    DMA_InitTypeDef cfg;
    DMAMUX_RequestGenTypeDef gen;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DMA1)); /* also clocks DMAMUX */
    cfg.peripheral_address = (uint32_t)&TIM2->CCR1;
    cfg.memory_address = (uint32_t)&g_table[0];
    cfg.direction = 1U; /* memory -> peripheral */
    cfg.count = (uint16_t)STEPS;
    cfg.peripheral_width = 2U; /* TIM2 is a 32-bit timer: 32-bit CCR1 */
    cfg.memory_width = 2U;
    cfg.peripheral_increment = 0U;
    cfg.memory_increment = 1U;
    cfg.circular = 1U;
    cfg.priority = 0U;
    EX_CHECK(DMA_Init(DMA_CH, &cfg));
    EX_CHECK(DMAMUX_SetRequest(DMA_CH, REQ_GEN0)); /* the generator is the "peripheral" */
    EX_CHECK(DMA_ClearFlags(DMA_CH, 0xFU));
    EX_CHECK(DMA_Enable(DMA_CH, 1U));

    gen.signal_id = SIG_TIM14_OC;
    gen.polarity = 1U; /* rising edge */
    gen.requests = 1U; /* one table step per trigger */
    gen.overrun_irq = 0U;
    EX_CHECK(DMAMUX_RequestGenConfig(GEN, &gen));
    EX_CHECK(DMAMUX_ClearGenOverrun((uint8_t)(1U << GEN)));
    EX_CHECK(DMAMUX_RequestGenEnable(GEN, 1U));
}

int main(void)
{
    uint32_t rounds = 0U;
    uint32_t last_print;
    uint8_t flags = 0U;
    uint8_t overrun = 0U;

    Ex_Init();
    Ex_Print("\r\nDMAMUX_RequestGenerator: TIM14_OC -> generator 0 -> DMA -> TIM2_CCR1 (LED)\r\n");
    BuildTable();
    LedPwm();
    TriggerTimer();
    DmaAndGenerator();
    EX_CHECK(TIM_Enable(TIM14, 1U)); /* triggers start now */
    last_print = Ex_Millis();

    for (;;)
    {
        EX_CHECK(DMA_Flags(DMA_CH, &flags));
        if ((flags & DMA_TE) != 0U)
        {
            Ex_Print("DMA transfer error\r\n");
            Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__);
        }
        if ((flags & DMA_TC) != 0U)
        {
            EX_CHECK(DMA_ClearFlags(DMA_CH, DMA_TC)); /* TC only: the channel keeps running */
            rounds++;
        }
        EX_CHECK(DMAMUX_GetGenOverrun(&overrun));
        if ((overrun & (uint8_t)(1U << GEN)) != 0U)
        {
            Ex_Print("generator overrun (trigger faster than the DMA serves it)\r\n");
            EX_CHECK(DMAMUX_ClearGenOverrun((uint8_t)(1U << GEN)));
        }
        if (Ex_Expired(last_print, 2000U) != 0U)
        {
            uint16_t remaining = 0U;

            last_print = Ex_Millis();
            EX_CHECK(DMA_Remaining(DMA_CH, &remaining));
            Ex_Print("breaths: ");
            Ex_PrintU32(rounds);
            Ex_Print(", table position ");
            Ex_PrintU32(STEPS - (uint32_t)remaining);
            Ex_Print("\r\n");
        }
    }
}

#else /* TIM2 */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nDMAMUX_RequestGenerator: needs a SKU with TIM2 (LED PWM)\r\n");
    for (;;)
    {
    }
}

#endif /* TIM2 */
