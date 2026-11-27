#ifndef STM32H7_CLK_LIMITS_H
#define STM32H7_CLK_LIMITS_H
/* Clock limits per voltage scale, shared by the PWR, RCC and FLASH drivers (private).
 * DS12110 Rev 11 section 7.3.1 Table 112 (rev V): fCPU / fHCLK / fPCLK.
 * DS12110 Table 137 (wide VCO) fPLL_P_OUT = fCPU limit (note 2); Table 138 (medium VCO, VCOL):
 * VOS1/VOS2 210 MHz, VOS3 200 MHz, VOS0 not listed -> 210 MHz (RCC-A14). */
#include <stdint.h>
#include "stm32h7_pwr.h"

#define CLK_MHZ(x) ((uint32_t)(x) * 1000000U)
/* 64-bit form for comparisons against 64-bit products: casting the 32-bit product would be a
 * composite-expression cast (MISRA C:2012 10.8). */
#define CLK_MHZ64(x) ((uint64_t)(x) * 1000000U)
#define CLK_REV_T_MAX_MHZ 400U
#define CLK_REV_T_MAX_HZ                                                                           \
    CLK_MHZ(CLK_REV_T_MAX_MHZ) /* REV_ID 0x2007 ceiling (PLAN section 5 question 2) */

static inline uint32_t ClkLim_Cpu(PWR_Vos vos)
{
    static const uint32_t lim[4] = {CLK_MHZ(480U), CLK_MHZ(400U), CLK_MHZ(300U), CLK_MHZ(200U)};
    return lim[(uint32_t)vos & 3U];
}

static inline uint32_t ClkLim_Hclk(PWR_Vos vos)
{
    static const uint32_t lim[4] = {CLK_MHZ(240U), CLK_MHZ(200U), CLK_MHZ(150U), CLK_MHZ(100U)};
    return lim[(uint32_t)vos & 3U];
}

static inline uint32_t ClkLim_Pclk(PWR_Vos vos)
{
    static const uint32_t lim[4] = {CLK_MHZ(120U), CLK_MHZ(100U), CLK_MHZ(75U), CLK_MHZ(50U)};
    return lim[(uint32_t)vos & 3U];
}

/* PLL1 P output limit at a scale: vcol = 1 when PLL1VCOSEL = 1 (medium VCO). */
static inline uint32_t ClkLim_PllP(PWR_Vos vos, uint32_t vcol)
{
    uint32_t lim = ClkLim_Cpu(vos);

    if (vcol != 0U)
    {
        lim = (vos == PWR_VOS3) ? CLK_MHZ(200U) : CLK_MHZ(210U);
    }
    return lim;
}

#endif /* STM32H7_CLK_LIMITS_H */
