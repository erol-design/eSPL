/* NVIC / SysTick helpers (Docs/v0.2_NVIC_CONTRACT.md). No static state, no waits. */
/* Library unit: spl_check.h link guard reference is produced here too (CHECK_LEVEL.md 3.2). */
#define SPL_LIBRARY_BUILD 1
#include "stm32h7_nvic.h"

/* Number of implemented priority bits are in bits 7:4 of IPR/SHPR/BASEPRI. */
#define NVIC_PRIO_SHIFT (8U - (uint32_t)__NVIC_PRIO_BITS)

/* Device interrupts with a CMSIS IRQn_Type name (stm32h743xx.h v1.10.7). A number in 0..149 that is
 * not listed has a 0 vector in the startup file and is rejected (contract IRQ validity, NVIC-T14).
 * The list is the CMSIS enum, not hand-written numbers: a newly named line changes it. */
#define NVIC_NAMED_WORD(w)                                                                         \
    (NVIC_NAMED_BIT((w), WWDG_IRQn) | NVIC_NAMED_BIT((w), PVD_AVD_IRQn) |                          \
     NVIC_NAMED_BIT((w), TAMP_STAMP_IRQn) | NVIC_NAMED_BIT((w), RTC_WKUP_IRQn) |                   \
     NVIC_NAMED_BIT((w), FLASH_IRQn) | NVIC_NAMED_BIT((w), RCC_IRQn) |                             \
     NVIC_NAMED_BIT((w), EXTI0_IRQn) | NVIC_NAMED_BIT((w), EXTI1_IRQn) |                           \
     NVIC_NAMED_BIT((w), EXTI2_IRQn) | NVIC_NAMED_BIT((w), EXTI3_IRQn) |                           \
     NVIC_NAMED_BIT((w), EXTI4_IRQn) | NVIC_NAMED_BIT((w), DMA1_Stream0_IRQn) |                    \
     NVIC_NAMED_BIT((w), DMA1_Stream1_IRQn) | NVIC_NAMED_BIT((w), DMA1_Stream2_IRQn) |             \
     NVIC_NAMED_BIT((w), DMA1_Stream3_IRQn) | NVIC_NAMED_BIT((w), DMA1_Stream4_IRQn) |             \
     NVIC_NAMED_BIT((w), DMA1_Stream5_IRQn) | NVIC_NAMED_BIT((w), DMA1_Stream6_IRQn) |             \
     NVIC_NAMED_BIT((w), ADC_IRQn) | NVIC_NAMED_BIT((w), FDCAN1_IT0_IRQn) |                        \
     NVIC_NAMED_BIT((w), FDCAN2_IT0_IRQn) | NVIC_NAMED_BIT((w), FDCAN1_IT1_IRQn) |                 \
     NVIC_NAMED_BIT((w), FDCAN2_IT1_IRQn) | NVIC_NAMED_BIT((w), EXTI9_5_IRQn) |                    \
     NVIC_NAMED_BIT((w), TIM1_BRK_IRQn) | NVIC_NAMED_BIT((w), TIM1_UP_IRQn) |                      \
     NVIC_NAMED_BIT((w), TIM1_TRG_COM_IRQn) | NVIC_NAMED_BIT((w), TIM1_CC_IRQn) |                  \
     NVIC_NAMED_BIT((w), TIM2_IRQn) | NVIC_NAMED_BIT((w), TIM3_IRQn) |                             \
     NVIC_NAMED_BIT((w), TIM4_IRQn) | NVIC_NAMED_BIT((w), I2C1_EV_IRQn) |                          \
     NVIC_NAMED_BIT((w), I2C1_ER_IRQn) | NVIC_NAMED_BIT((w), I2C2_EV_IRQn) |                       \
     NVIC_NAMED_BIT((w), I2C2_ER_IRQn) | NVIC_NAMED_BIT((w), SPI1_IRQn) |                          \
     NVIC_NAMED_BIT((w), SPI2_IRQn) | NVIC_NAMED_BIT((w), USART1_IRQn) |                           \
     NVIC_NAMED_BIT((w), USART2_IRQn) | NVIC_NAMED_BIT((w), USART3_IRQn) |                         \
     NVIC_NAMED_BIT((w), EXTI15_10_IRQn) | NVIC_NAMED_BIT((w), RTC_Alarm_IRQn) |                   \
     NVIC_NAMED_BIT((w), TIM8_BRK_TIM12_IRQn) | NVIC_NAMED_BIT((w), TIM8_UP_TIM13_IRQn) |          \
     NVIC_NAMED_BIT((w), TIM8_TRG_COM_TIM14_IRQn) | NVIC_NAMED_BIT((w), TIM8_CC_IRQn) |            \
     NVIC_NAMED_BIT((w), DMA1_Stream7_IRQn) | NVIC_NAMED_BIT((w), FMC_IRQn) |                      \
     NVIC_NAMED_BIT((w), SDMMC1_IRQn) | NVIC_NAMED_BIT((w), TIM5_IRQn) |                           \
     NVIC_NAMED_BIT((w), SPI3_IRQn) | NVIC_NAMED_BIT((w), UART4_IRQn) |                            \
     NVIC_NAMED_BIT((w), UART5_IRQn) | NVIC_NAMED_BIT((w), TIM6_DAC_IRQn) |                        \
     NVIC_NAMED_BIT((w), TIM7_IRQn) | NVIC_NAMED_BIT((w), DMA2_Stream0_IRQn) |                     \
     NVIC_NAMED_BIT((w), DMA2_Stream1_IRQn) | NVIC_NAMED_BIT((w), DMA2_Stream2_IRQn) |             \
     NVIC_NAMED_BIT((w), DMA2_Stream3_IRQn) | NVIC_NAMED_BIT((w), DMA2_Stream4_IRQn) |             \
     NVIC_NAMED_BIT((w), ETH_IRQn) | NVIC_NAMED_BIT((w), ETH_WKUP_IRQn) |                          \
     NVIC_NAMED_BIT((w), FDCAN_CAL_IRQn) | NVIC_NAMED_BIT((w), DMA2_Stream5_IRQn) |                \
     NVIC_NAMED_BIT((w), DMA2_Stream6_IRQn) | NVIC_NAMED_BIT((w), DMA2_Stream7_IRQn) |             \
     NVIC_NAMED_BIT((w), USART6_IRQn) | NVIC_NAMED_BIT((w), I2C3_EV_IRQn) |                        \
     NVIC_NAMED_BIT((w), I2C3_ER_IRQn) | NVIC_NAMED_BIT((w), OTG_HS_EP1_OUT_IRQn) |                \
     NVIC_NAMED_BIT((w), OTG_HS_EP1_IN_IRQn) | NVIC_NAMED_BIT((w), OTG_HS_WKUP_IRQn) |             \
     NVIC_NAMED_BIT((w), OTG_HS_IRQn) | NVIC_NAMED_BIT((w), DCMI_IRQn) |                           \
     NVIC_NAMED_BIT((w), RNG_IRQn) | NVIC_NAMED_BIT((w), FPU_IRQn) |                               \
     NVIC_NAMED_BIT((w), UART7_IRQn) | NVIC_NAMED_BIT((w), UART8_IRQn) |                           \
     NVIC_NAMED_BIT((w), SPI4_IRQn) | NVIC_NAMED_BIT((w), SPI5_IRQn) |                             \
     NVIC_NAMED_BIT((w), SPI6_IRQn) | NVIC_NAMED_BIT((w), SAI1_IRQn) |                             \
     NVIC_NAMED_BIT((w), LTDC_IRQn) | NVIC_NAMED_BIT((w), LTDC_ER_IRQn) |                          \
     NVIC_NAMED_BIT((w), DMA2D_IRQn) | NVIC_NAMED_BIT((w), SAI2_IRQn) |                            \
     NVIC_NAMED_BIT((w), QUADSPI_IRQn) | NVIC_NAMED_BIT((w), LPTIM1_IRQn) |                        \
     NVIC_NAMED_BIT((w), CEC_IRQn) | NVIC_NAMED_BIT((w), I2C4_EV_IRQn) |                           \
     NVIC_NAMED_BIT((w), I2C4_ER_IRQn) | NVIC_NAMED_BIT((w), SPDIF_RX_IRQn) |                      \
     NVIC_NAMED_BIT((w), OTG_FS_EP1_OUT_IRQn) | NVIC_NAMED_BIT((w), OTG_FS_EP1_IN_IRQn) |          \
     NVIC_NAMED_BIT((w), OTG_FS_WKUP_IRQn) | NVIC_NAMED_BIT((w), OTG_FS_IRQn) |                    \
     NVIC_NAMED_BIT((w), DMAMUX1_OVR_IRQn) | NVIC_NAMED_BIT((w), HRTIM1_Master_IRQn) |             \
     NVIC_NAMED_BIT((w), HRTIM1_TIMA_IRQn) | NVIC_NAMED_BIT((w), HRTIM1_TIMB_IRQn) |               \
     NVIC_NAMED_BIT((w), HRTIM1_TIMC_IRQn) | NVIC_NAMED_BIT((w), HRTIM1_TIMD_IRQn) |               \
     NVIC_NAMED_BIT((w), HRTIM1_TIME_IRQn) | NVIC_NAMED_BIT((w), HRTIM1_FLT_IRQn) |                \
     NVIC_NAMED_BIT((w), DFSDM1_FLT0_IRQn) | NVIC_NAMED_BIT((w), DFSDM1_FLT1_IRQn) |               \
     NVIC_NAMED_BIT((w), DFSDM1_FLT2_IRQn) | NVIC_NAMED_BIT((w), DFSDM1_FLT3_IRQn) |               \
     NVIC_NAMED_BIT((w), SAI3_IRQn) | NVIC_NAMED_BIT((w), SWPMI1_IRQn) |                           \
     NVIC_NAMED_BIT((w), TIM15_IRQn) | NVIC_NAMED_BIT((w), TIM16_IRQn) |                           \
     NVIC_NAMED_BIT((w), TIM17_IRQn) | NVIC_NAMED_BIT((w), MDIOS_WKUP_IRQn) |                      \
     NVIC_NAMED_BIT((w), MDIOS_IRQn) | NVIC_NAMED_BIT((w), JPEG_IRQn) |                            \
     NVIC_NAMED_BIT((w), MDMA_IRQn) | NVIC_NAMED_BIT((w), SDMMC2_IRQn) |                           \
     NVIC_NAMED_BIT((w), HSEM1_IRQn) | NVIC_NAMED_BIT((w), ADC3_IRQn) |                            \
     NVIC_NAMED_BIT((w), DMAMUX2_OVR_IRQn) | NVIC_NAMED_BIT((w), BDMA_Channel0_IRQn) |             \
     NVIC_NAMED_BIT((w), BDMA_Channel1_IRQn) | NVIC_NAMED_BIT((w), BDMA_Channel2_IRQn) |           \
     NVIC_NAMED_BIT((w), BDMA_Channel3_IRQn) | NVIC_NAMED_BIT((w), BDMA_Channel4_IRQn) |           \
     NVIC_NAMED_BIT((w), BDMA_Channel5_IRQn) | NVIC_NAMED_BIT((w), BDMA_Channel6_IRQn) |           \
     NVIC_NAMED_BIT((w), BDMA_Channel7_IRQn) | NVIC_NAMED_BIT((w), COMP_IRQn) |                    \
     NVIC_NAMED_BIT((w), LPTIM2_IRQn) | NVIC_NAMED_BIT((w), LPTIM3_IRQn) |                         \
     NVIC_NAMED_BIT((w), LPTIM4_IRQn) | NVIC_NAMED_BIT((w), LPTIM5_IRQn) |                         \
     NVIC_NAMED_BIT((w), LPUART1_IRQn) | NVIC_NAMED_BIT((w), CRS_IRQn) |                           \
     NVIC_NAMED_BIT((w), ECC_IRQn) | NVIC_NAMED_BIT((w), SAI4_IRQn) |                              \
     NVIC_NAMED_BIT((w), WAKEUP_PIN_IRQn))

#define NVIC_NAMED_BIT(w, irq)                                                                     \
    (((((uint32_t)(irq)) >> 5U) == (w)) ? ((uint32_t)1U << (((uint32_t)(irq)) & 31U)) : 0U)

static const uint32_t nvic_named[] = {NVIC_NAMED_WORD(0U), NVIC_NAMED_WORD(1U),
                                      NVIC_NAMED_WORD(2U), NVIC_NAMED_WORD(3U),
                                      NVIC_NAMED_WORD(4U)};
/* CCL-2 YAP-03: one word per 32 lines up to NVIC_IRQ_MAX. */
_Static_assert((sizeof(nvic_named) / sizeof(nvic_named[0])) == (((uint32_t)NVIC_IRQ_MAX >> 5U) + 1U),
               "nvic_named must cover every line up to NVIC_IRQ_MAX");

/* Device interrupt (0..NVIC_IRQ_MAX, named, not FPU_IRQn). No hardware access. */
static SPL_Status NVIC_CheckDeviceIrq(IRQn_Type irq)
{
    int32_t n = (int32_t)irq;
    uint32_t u;

    SPL_REQUIRE(n >= 0, SPL_ERR_PARAM);
    SPL_REQUIRE(n <= (int32_t)NVIC_IRQ_MAX, SPL_ERR_PARAM);
    u = (uint32_t)n;
    SPL_REQUIRE((nvic_named[u >> 5U] & ((uint32_t)1U << (u & 31U))) != 0U,
                SPL_ERR_PARAM); /* unnamed line: startup vector is 0 (contract NVIC-T14) */
    if (irq == FPU_IRQn)
    {
        /* ERRATA ES0392 2.1.6: FPU interrupt not connected to NVIC line 81 (HW-010) */
        return SPL_ERR_UNSUPPORTED;
    }
    return SPL_OK;
}

/* Device interrupt or a core exception with a configurable priority (SHPR). */
static SPL_Status NVIC_CheckPrioIrq(IRQn_Type irq)
{
    switch (irq)
    {
    case MemoryManagement_IRQn:
    case BusFault_IRQn:
    case UsageFault_IRQn:
    case SVCall_IRQn:
    case DebugMonitor_IRQn:
    case PendSV_IRQn:
    case SysTick_IRQn:
        return SPL_OK;
    default:
        return NVIC_CheckDeviceIrq(irq);
    }
}

/* Preemption bits of the current grouping: PRIGROUP 0..3 -> 4, 4..7 -> 3..0. */
static uint32_t NVIC_PreemptBits(void)
{
    uint32_t prigroup = (uint32_t)((SCB->AIRCR & SCB_AIRCR_PRIGROUP_Msk) >> SCB_AIRCR_PRIGROUP_Pos);

    return (prigroup <= 3U) ? (uint32_t)__NVIC_PRIO_BITS : (7U - prigroup);
}

/* 1 when MSR BASEPRI would be ignored (unprivileged Thread mode). */
static uint32_t NVIC_IsUnprivilegedThread(void)
{
    return ((__get_IPSR() == 0U) && ((__get_CONTROL() & 1U) != 0U)) ? 1U : 0U;
}

SPL_Status NVIC_SetGrouping(uint32_t preempt_bits)
{
    SPL_REQUIRE(preempt_bits <= (uint32_t)__NVIC_PRIO_BITS, SPL_ERR_PARAM);
    /* Single write, AIRCR not read: SYSRESETREQ/VECTCLRACTIVE/VECTRESET are written 0 (KSM-34). */
    SCB->AIRCR = (uint32_t)((0x5FAUL << SCB_AIRCR_VECTKEY_Pos) |
                            ((7UL - preempt_bits) << SCB_AIRCR_PRIGROUP_Pos));
    __DSB();
    __ISB();
    return SPL_OK;
}

SPL_Status NVIC_GetGrouping(uint32_t *preempt_bits)
{
    SPL_REQUIRE(preempt_bits != NULL, SPL_ERR_PARAM);
    *preempt_bits = NVIC_PreemptBits();
    return SPL_OK;
}

SPL_Status NVIC_SetIrqPriority(IRQn_Type irq, uint32_t preempt, uint32_t sub)
{
    SPL_Status st = NVIC_CheckPrioIrq(irq);
    uint32_t pb;
    uint32_t sb;

    if (st != SPL_OK)
    {
        return st;
    }
    pb = NVIC_PreemptBits();
    sb = (uint32_t)__NVIC_PRIO_BITS - pb;
    SPL_REQUIRE(preempt < ((uint32_t)1U << pb), SPL_ERR_PARAM);
    SPL_REQUIRE(sub < ((uint32_t)1U << sb),
                SPL_ERR_PARAM); /* CMSIS NVIC_EncodePriority would mask silently */
    NVIC_SetPriority(irq, (preempt << sb) | sub); /* one IPR / SHPR byte */
    return SPL_OK;
}

SPL_Status NVIC_GetIrqPriority(IRQn_Type irq, uint32_t *preempt, uint32_t *sub)
{
    SPL_Status st = NVIC_CheckPrioIrq(irq);
    uint32_t sb;
    uint32_t enc;

    if (st != SPL_OK)
    {
        return st;
    }
    SPL_REQUIRE(preempt != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(sub != NULL, SPL_ERR_PARAM);
    sb = (uint32_t)__NVIC_PRIO_BITS - NVIC_PreemptBits();
    enc = NVIC_GetPriority(irq);
    *preempt = enc >> sb;
    *sub = enc & (((uint32_t)1U << sb) - 1U);
    return SPL_OK;
}

SPL_Status NVIC_Enable(IRQn_Type irq)
{
    SPL_Status st = NVIC_CheckDeviceIrq(irq);

    if (st != SPL_OK)
    {
        return st;
    }
    NVIC_EnableIRQ(irq);
    return SPL_OK;
}

SPL_Status NVIC_Disable(IRQn_Type irq)
{
    SPL_Status st = NVIC_CheckDeviceIrq(irq);

    if (st != SPL_OK)
    {
        return st;
    }
    NVIC_DisableIRQ(irq); /* ICER write, DSB, ISB (CMSIS) */
    return SPL_OK;
}

SPL_Status NVIC_IsEnabled(IRQn_Type irq, uint32_t *enabled)
{
    SPL_Status st = NVIC_CheckDeviceIrq(irq);

    if (st != SPL_OK)
    {
        return st;
    }
    SPL_REQUIRE(enabled != NULL, SPL_ERR_PARAM);
    *enabled = NVIC_GetEnableIRQ(irq);
    return SPL_OK;
}

SPL_Status NVIC_SetPending(IRQn_Type irq)
{
    SPL_Status st = NVIC_CheckDeviceIrq(irq);

    if (st != SPL_OK)
    {
        return st;
    }
    NVIC_SetPendingIRQ(irq);
    __DSB();
    return SPL_OK;
}

SPL_Status NVIC_ClearPending(IRQn_Type irq)
{
    SPL_Status st = NVIC_CheckDeviceIrq(irq);
    uint32_t w;

    if (st != SPL_OK)
    {
        return st;
    }
    w = ((uint32_t)irq) >> 5U;
    NVIC->ICPR[w] = (uint32_t)1U << (((uint32_t)irq) & 31U);
    (void)NVIC->ICPR[w]; /* METHOD 1.7 clear-API read-back (contract NVIC-9) */
    __DSB();
    return SPL_OK;
}

SPL_Status NVIC_GetPending(IRQn_Type irq, uint32_t *pending)
{
    SPL_Status st = NVIC_CheckDeviceIrq(irq);

    if (st != SPL_OK)
    {
        return st;
    }
    SPL_REQUIRE(pending != NULL, SPL_ERR_PARAM);
    *pending = NVIC_GetPendingIRQ(irq);
    return SPL_OK;
}

SPL_Status NVIC_RaiseMask(uint32_t preempt, uint32_t *prev)
{
    uint32_t pb;

    SPL_REQUIRE(prev != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(preempt != 0U,
                SPL_ERR_PARAM); /* BASEPRI = 0 would be a critical section without a mask */
    SPL_REQUIRE(NVIC_IsUnprivilegedThread() == 0U,
                SPL_ERR_STATE); /* MSR BASEPRI is ignored unprivileged */
    pb = NVIC_PreemptBits();
    SPL_REQUIRE(pb != 0U, SPL_ERR_STATE); /* no preemption level exists in this grouping */
    SPL_REQUIRE(preempt < ((uint32_t)1U << pb), SPL_ERR_PARAM);
    *prev = __get_BASEPRI();
    __set_BASEPRI_MAX((preempt << ((uint32_t)__NVIC_PRIO_BITS - pb)) << NVIC_PRIO_SHIFT);
    __ISB();
    return SPL_OK;
}

SPL_Status NVIC_RestoreMask(uint32_t prev)
{
    SPL_REQUIRE((prev & 0x0FU) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(prev <= 0xF0U, SPL_ERR_PARAM);
    SPL_REQUIRE(NVIC_IsUnprivilegedThread() == 0U, SPL_ERR_STATE);
    __set_BASEPRI(prev);
    __ISB();
    return SPL_OK;
}

SPL_Status NVIC_SysTickConfig(uint32_t reload, uint32_t interrupt)
{
    SPL_REQUIRE(reload != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(reload <= (uint32_t)SysTick_LOAD_RELOAD_Msk, SPL_ERR_PARAM);
    SPL_REQUIRE(interrupt <= 1U, SPL_ERR_PARAM);         /* checked before SYST_CSR is read */
    if ((SysTick->CTRL & SysTick_CTRL_ENABLE_Msk) != 0U) /* read clears COUNTFLAG */
    {
        return SPL_ERR_STATE; /* running: may belong to an RTOS, stop it first */
    }
    SysTick->LOAD = reload;
    SysTick->VAL = 0U; /* clears the counter and COUNTFLAG */
    SysTick->CTRL =
        (uint32_t)(SysTick_CTRL_CLKSOURCE_Msk |
                   ((interrupt != 0U) ? SysTick_CTRL_TICKINT_Msk : 0UL) | SysTick_CTRL_ENABLE_Msk);
    return SPL_OK;
}

SPL_Status NVIC_SysTickStop(void)
{
    SysTick->CTRL = (uint32_t)SysTick_CTRL_CLKSOURCE_Msk; /* no read: COUNTFLAG untouched */
    return SPL_OK;
}

SPL_Status NVIC_SysTickPollWrap(uint32_t *wrapped)
{
    uint32_t ctrl;

    SPL_REQUIRE(wrapped != NULL, SPL_ERR_PARAM);
    ctrl = SysTick->CTRL; /* single read; clears COUNTFLAG */
    SPL_REQUIRE((ctrl & SysTick_CTRL_ENABLE_Msk) != 0U, SPL_ERR_STATE);
    *wrapped = ((ctrl & SysTick_CTRL_COUNTFLAG_Msk) != 0U) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status NVIC_SysTickGetCurrent(uint32_t *value)
{
    SPL_REQUIRE(value != NULL, SPL_ERR_PARAM);
    *value = (uint32_t)(SysTick->VAL & SysTick_VAL_CURRENT_Msk);
    return SPL_OK;
}
