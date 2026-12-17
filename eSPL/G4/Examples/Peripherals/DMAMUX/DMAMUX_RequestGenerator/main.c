/* SPDX-License-Identifier: MIT */
/* DMAMUX_RequestGenerator: LD2 breathes without the CPU. LPTIM1 runs a 20 Hz PWM whose internal
 * output signal lptim_out is trigger input 20 of DMAMUX request generator 0; every rising edge
 * makes the generator issue one DMA request, and DMA1 channel 1 then copies the next value of a
 * 40-entry brightness table into TIM2_CCR1, the PWM duty of LD2 (PA5 = TIM2_CH1, AF1). The table
 * is read circularly: one breath every 2 s. The main loop only counts the finished table rounds
 * and prints them.
 *   LPTIM1 (no pin)  kernel PCLK1 16 MHz / 128 = 125 kHz, ARR 6249 -> 6250 counts = 50 ms
 *                    (20 Hz), CMP 3124 (wanted 3125 - 1, ERRATA ES0431 2.9.3) -> lptim_out
 *   generator 0      SIG_ID 20 = LPTIM1_OUT (RM0440 Table 94), rising edge, 1 request per edge
 *                    (GNBREQ 0) -> DMAMUX request input 1 = DMAMUX_Req G0 (RM0440 Table 93)
 *   DMA1 channel 1   table -> TIM2_CCR1, memory -> peripheral, 32 bit, circular
 *   TIM2 CH1 (PA5)   16 MHz / 16 = 1 MHz, ARR 999 -> 1 kHz PWM, CCR1 0..1000 = duty in 0.1 %
 * On STM32G4 the request generator has no timer trigger inputs (only EXTI lines 0..15, the four
 * DMAMUX channel events and LPTIM1_OUT); LPTIM1 takes the role TIM14 had on STM32G0.
 *
 * DRIVER GAP: stm32g4_dmamux.h does not implement the request generator (scope note in the
 * header). DMAMUX1_RequestGenerator0->RGCR, DMAMUX1_RequestGenStatus->RGSR and ->RGCFR are
 * written directly here (CMSIS names), following RM0440 13.4.5 / 13.6.4..13.6.6:
 *   GNBREQ only while GE = 0; GE set last, after the DMA channel is ready; overrun flag OF0
 *   cleared through RGCFR (write 1).
 * ERRATA ES0431 2.4.2 / 2.4.3: OFx may stay clear when the trigger comes together with the last
 *   request, or while RGCFR is written: the overrun flag is a hint, not proof of no overrun.
 *   Here the trigger period (50 ms) is far longer than one DMA transfer (well under 1 us).
 * Shows: the generator request (id 1..4 = generator 0..3) routed to a DMA channel like any
 * peripheral request (DMAMUX_SetRequest, channel disabled), the LPTIM1 polling start sequence
 * (Init, Enable, ARR then CMP with a bounded LPTIM_SyncStatus wait each, Start), the TIM2 PWM
 * with CCR preload (a DMA write takes effect at the next PWM period, no glitch), TC polled with
 * DMA_Flags and cleared alone (no GIF while EN = 1, ERRATA ES0431 2.3.1). */
#include "ex_board.h"

#if defined(TIM2) && defined(LPTIM1)

#define STEPS 40U
#define PWM_PERIOD 1000U
#define REQ_GEN0 1U            /* RM0440 Table 93: DMAMUX_Req G0 */
#define SIG_LPTIM1_OUT 20U     /* RM0440 Table 94 */
#define LPTIM_PRESC_128 7U     /* PRESC field: /128 */
#define LPTIM_ARR 6249U        /* 125 kHz / 6250 = 20 Hz */
#define LPTIM_CMP (3125U - 1U) /* ERRATA ES0431 2.9.3: CMP = wanted - 1 */
#define TIM2_AF 1U             /* PA5 AF1 = TIM2_CH1 */
#define DMA_TC 0x2U            /* channel flag nibble: GIF 1, TCIF 2, HTIF 4, TEIF 8 */
#define DMA_TE 0x8U
#define DMA_CH DMA1_Channel1
#define WAIT_MS 10U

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

    /* PA5 from GPIO output (ex_board) to alternate function 1 = TIM2_CH1. */
    GPIO_StructInit(&pin);
    pin.pins = 1UL << EX_LED_PIN;
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_LOW;
    pin.pull = (uint32_t)GPIO_NO_PULL;
    pin.alternate = TIM2_AF;
    EX_CHECK(GPIO_Init(EX_LED_PORT, &pin));

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_TIM2));
    base.prescaler = 15U; /* 16 MHz / 16 = 1 MHz */
    base.period = PWM_PERIOD - 1U;
    base.auto_reload_preload = 1U;
    EX_CHECK(TIM_BaseInit(TIM2, &base));
    oc.mode = (uint32_t)TIM_OC_PWM1;
    oc.compare = 0U;
    oc.inverted = 0U;
    oc.preload = 1U; /* a DMA write takes effect at the next PWM period: no glitch */
    EX_CHECK(TIM_OutputCompareInit(TIM2, 1U, &oc));
    EX_CHECK(TIM_GenerateUpdate(TIM2)); /* load PSC, ARR and CCR1 */
    EX_CHECK(TIM_ChannelEnable(TIM2, 1U, 1U));
    EX_CHECK(TIM_Enable(TIM2, 1U));
}

static void TriggerTimer(LPTIM_SyncTypeDef *sync)
{
    LPTIM_InitTypeDef init;

    EX_CHECK(RCC_SetKernelClock(RCC_KERNEL_LPTIM1, RCC_KCLK_PCLK));
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_LPTIM1));
    init.clock_source = LPTIM_CLOCK_INTERNAL;
    init.clock_polarity = LPTIM_CKPOL_RISING;
    init.clock_filter = 0U;
    init.trigger_filter = 0U;
    init.prescaler = LPTIM_PRESC_128;
    init.trigger_source = 0U;
    init.trigger_edge = LPTIM_TRIGGER_SOFTWARE;
    init.timeout = 0U;
    init.set_once = 0U; /* PWM waveform: one rising edge of lptim_out per period */
    init.polarity = 0U;
    init.preload = 0U;
    init.count_external = 0U;
    init.encoder = 0U;
    EX_CHECK(LPTIM_Init(LPTIM1, &init));
    EX_CHECK(LPTIM_Enable(LPTIM1));
    /* ARR first (growing from the reset value 1), then CMP (must stay below ARR); each write
     * is acknowledged by ARROK / CMPOK from the kernel clock domain: bounded wait. */
    EX_WAIT(LPTIM_SetAutoReload(LPTIM1, sync, LPTIM_ARR), WAIT_MS);
    EX_WAIT(LPTIM_SyncStatus(LPTIM1, sync), WAIT_MS);
    EX_WAIT(LPTIM_SetCompare(LPTIM1, sync, LPTIM_CMP), WAIT_MS);
    EX_WAIT(LPTIM_SyncStatus(LPTIM1, sync), WAIT_MS);
}

static void DmaAndGenerator(void)
{
    DMA_InitTypeDef cfg;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DMA1));
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DMAMUX1));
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
    EX_CHECK(DMA_ClearFlags(DMA_CH, 0xFU));        /* channel off: GIF may be cleared */
    EX_CHECK(DMA_Enable(DMA_CH, 1U));

    /* Direct register access (driver gap, see the file header). GE = 0 while GNBREQ, GPOL and
     * SIG_ID are written; then the stale overrun flag is cleared and GE set alone. */
    DMAMUX1_RequestGenerator0->RGCR = 0U;
    DMAMUX1_RequestGenerator0->RGCR = (0UL << DMAMUX_RGxCR_GNBREQ_Pos) | /* 1 request */
                                      (1UL << DMAMUX_RGxCR_GPOL_Pos) |   /* rising edge */
                                      ((uint32_t)SIG_LPTIM1_OUT << DMAMUX_RGxCR_SIG_ID_Pos);
    DMAMUX1_RequestGenStatus->RGCFR = DMAMUX_RGCFR_COF0;
    DMAMUX1_RequestGenerator0->RGCR |= DMAMUX_RGxCR_GE;
}

int main(void)
{
    LPTIM_SyncTypeDef sync = {0U, 0U};
    uint32_t rounds = 0U;
    uint32_t last_print;
    uint8_t flags = 0U;

    Ex_Init();
    Ex_Print(
        "\r\nDMAMUX_RequestGenerator: LPTIM1_OUT -> generator 0 -> DMA -> TIM2_CCR1 (LD2)\r\n");
    BuildTable();
    LedPwm();
    TriggerTimer(&sync);
    DmaAndGenerator();
    EX_CHECK(LPTIM_Start(LPTIM1, LPTIM_START_CONTINUOUS)); /* triggers start now */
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
        if ((DMAMUX1_RequestGenStatus->RGSR & DMAMUX_RGSR_OF0) != 0U)
        {
            Ex_Print("generator overrun (trigger faster than the DMA serves it)\r\n");
            DMAMUX1_RequestGenStatus->RGCFR = DMAMUX_RGCFR_COF0;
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

#else /* TIM2 && LPTIM1 */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nDMAMUX_RequestGenerator: needs a SKU with TIM2 and LPTIM1 (NUCLEO-G431RB)\r\n");
    for (;;)
    {
    }
}

#endif /* TIM2 && LPTIM1 */
