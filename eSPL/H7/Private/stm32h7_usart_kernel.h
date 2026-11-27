#ifndef STM32H7_USART_KERNEL_H
#define STM32H7_USART_KERNEL_H
/* USART / UART / LPUART kernel clock groups, shared by the RCC (RCCK-1..5) and PWR (RCCK-5)
 * drivers (private). Docs/v0.3_RCC_KERNEL_CONTRACT.md.
 *
 * Layer dependency (contract, review k-13): RCC and PWR READ the USART register map (CMSIS
 * USART_TypeDef, CR1.UE only), RCC_APB1LENR / APB2ENR / APB4ENR and RCC_D2CCIP2R / D3CCIPR. They
 * never call the USART driver and never write a USART register. A USART whose bus clock is off
 * (ENR = 0) is not read (USART-A11).
 *
 * Kernel clock ceiling: RM0433 Rev 9 Table 60 rows "USART1,6", "USART2,3 / UART4,5,7,8",
 * "LPUART1": VOS0 125, VOS1 100, VOS2 75, VOS3 50 MHz. (The contract names
 * stm32h7_clk_limits.h for ClkLim_UsartKernel; it lives here to keep the v0.2 limits header
 * unchanged.) */
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"
#include "stm32h7_pwr.h"
#include "stm32h7_rcc.h"
#include "stm32h7_clk_limits.h"

#define UKER_NGROUP 3U
#define UKER_SRC_PCLK 0U
#define UKER_SRC_PLL2Q 1U
#define UKER_SRC_PLL3Q 2U
#define UKER_SRC_HSI 3U
#define UKER_SRC_CSI 4U
#define UKER_SRC_LSE 5U
#define UKER_HSI_HZ CLK_MHZ(64U)
#define UKER_CSI_HZ CLK_MHZ(4U)
#define UKER_LSE_HZ 32768U

static inline uint32_t ClkLim_UsartKernel(PWR_Vos vos)
{
    static const uint32_t lim[4] = {CLK_MHZ(125U), CLK_MHZ(100U), CLK_MHZ(75U), CLK_MHZ(50U)};
    return lim[(uint32_t)vos & 3U];
}

/* Selector field (RM0433 8.7.21 USART16SEL [5:3] / USART234578SEL [2:0], 8.7.22 LPUART1SEL). */
static inline uint32_t UsartKer_Sel(uint32_t grp)
{
    uint32_t v;

    if (grp == 0U)
    {
        v = (RCC->D2CCIP2R & RCC_D2CCIP2R_USART16SEL_Msk) >> RCC_D2CCIP2R_USART16SEL_Pos;
    }
    else if (grp == 1U)
    {
        v = (RCC->D2CCIP2R & RCC_D2CCIP2R_USART28SEL_Msk) >> RCC_D2CCIP2R_USART28SEL_Pos;
    }
    else
    {
        v = (RCC->D3CCIPR & RCC_D3CCIPR_LPUART1SEL_Msk) >> RCC_D3CCIPR_LPUART1SEL_Pos;
    }
    return v;
}

/* Instance i (0..5) of group grp: its ENR register bit and register block; 0 when none. */
static inline uint32_t UsartKer_Member(uint32_t grp, uint32_t i, const volatile uint32_t **enr,
                                       const USART_TypeDef **u)
{
    static const uint32_t apb1l_bits[6] = {RCC_APB1LENR_USART2EN, RCC_APB1LENR_USART3EN,
                                           RCC_APB1LENR_UART4EN,  RCC_APB1LENR_UART5EN,
                                           RCC_APB1LENR_UART7EN,  RCC_APB1LENR_UART8EN};
    static USART_TypeDef *const apb1l_inst[6] = {USART2, USART3, UART4, UART5, UART7, UART8};
    uint32_t bit = 0U;

    if (grp == 0U)
    {
        if (i < 2U)
        {
            *enr = &RCC->APB2ENR;
            *u = (i == 0U) ? USART1 : USART6;
            bit = (i == 0U) ? RCC_APB2ENR_USART1EN : RCC_APB2ENR_USART6EN;
        }
    }
    else if (grp == 1U)
    {
        if (i < 6U)
        {
            *enr = &RCC->APB1LENR;
            *u = apb1l_inst[i];
            bit = apb1l_bits[i];
        }
    }
    else
    {
        if (i == 0U)
        {
            *enr = &RCC->APB4ENR;
            *u = LPUART1;
            bit = RCC_APB4ENR_LPUART1EN;
        }
    }
    return bit;
}

/* 1 when at least one instance of the group has its bus clock enabled (RCCK-4). */
static inline uint32_t UsartKer_GroupClocked(uint32_t grp)
{
    const volatile uint32_t *enr = (const volatile uint32_t *)0;
    const USART_TypeDef *u = (const USART_TypeDef *)0;
    uint32_t i;
    uint32_t bit;

    for (i = 0U; i < 6U; i++)
    {
        bit = UsartKer_Member(grp, i, &enr, &u);
        if ((bit != 0U) && ((*enr & bit) != 0U))
        {
            return 1U;
        }
    }
    return 0U;
}

/* "Running group" (contract): an instance with ENR = 1 and CR1.UE = 1. CR1 is read only when the
 * bus clock is on. */
static inline uint32_t UsartKer_GroupRunning(uint32_t grp)
{
    const volatile uint32_t *enr = (const volatile uint32_t *)0;
    const USART_TypeDef *u = (const USART_TypeDef *)0;
    uint32_t i;
    uint32_t bit;

    for (i = 0U; i < 6U; i++)
    {
        bit = UsartKer_Member(grp, i, &enr, &u);
        if ((bit != 0U) && ((*enr & bit) != 0U) && ((u->CR1 & USART_CR1_UE) != 0U))
        {
            return 1U;
        }
    }
    return 0U;
}

/* 1 when a running group selects source code src. */
static inline uint32_t UsartKer_RunningOn(uint32_t src)
{
    uint32_t g;

    for (g = 0U; g < UKER_NGROUP; g++)
    {
        if ((UsartKer_Sel(g) == src) && (UsartKer_GroupRunning(g) != 0U))
        {
            return 1U;
        }
    }
    return 0U;
}

/* Kernel clock of group grp with selector sel, from clocks c (PCLK) and RCC_CR / RCC_BDCR.
 * STATE: source off / not ready; BUSY: HSIDIVF = 0; UNSUPPORTED: PLL2Q / PLL3Q (K-1);
 * ERR_HW: reserved code (kernel clock disabled). */
static inline SPL_Status UsartKer_Hz(uint32_t grp, uint32_t sel, const RCC_ClocksTypeDef *c,
                                     uint32_t *hz)
{
    uint32_t cr = RCC->CR;

    switch (sel)
    {
    case UKER_SRC_PCLK:
        *hz = (grp == 0U) ? c->pclk2_hz : ((grp == 1U) ? c->pclk1_hz : c->pclk4_hz);
        return SPL_OK;
    case UKER_SRC_HSI:
        if (((cr & RCC_CR_HSION) == 0U) || ((cr & RCC_CR_HSIRDY) == 0U))
        {
            return SPL_ERR_STATE;
        }
        if ((cr & RCC_CR_HSIDIVF) == 0U)
        {
            return SPL_BUSY;
        }
        *hz = UKER_HSI_HZ >> ((cr & RCC_CR_HSIDIV) >> RCC_CR_HSIDIV_Pos);
        return SPL_OK;
    case UKER_SRC_CSI:
        if (((cr & RCC_CR_CSION) == 0U) || ((cr & RCC_CR_CSIRDY) == 0U))
        {
            return SPL_ERR_STATE;
        }
        *hz = UKER_CSI_HZ;
        return SPL_OK;
    case UKER_SRC_LSE:
        if ((RCC->BDCR & (RCC_BDCR_LSEON | RCC_BDCR_LSERDY)) != (RCC_BDCR_LSEON | RCC_BDCR_LSERDY))
        {
            return SPL_ERR_STATE;
        }
        *hz = UKER_LSE_HZ;
        return SPL_OK;
    case UKER_SRC_PLL2Q:
    case UKER_SRC_PLL3Q:
        return SPL_ERR_UNSUPPORTED;
    default:
        return SPL_ERR_HW;
    }
}

#endif /* STM32H7_USART_KERNEL_H */
