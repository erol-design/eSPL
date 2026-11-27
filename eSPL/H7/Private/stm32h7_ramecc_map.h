#ifndef STM32H7_RAMECC_MAP_H
#define STM32H7_RAMECC_MAP_H
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_ramecc.h"

/* RAMECC monitor table of the STM32H743 (RM0433 Rev 9 Table 11, addresses Table 8; compared with
 * the CMSIS RAMECCn_Monitorx blocks by Tests/test_capability_cmsis.c and test_v04b_ramecc.c).
 * Index n is the RAMECC_Monitor value. Monitor x of a unit sits at unit base + 0x20 * x; inside a
 * monitor block CR +0x00, SR +0x04, FAR +0x08, FDRL +0x0C, FDRH +0x10, FECR +0x14. */

static RAMECC_TypeDef *const ramecc_unit[] = {RAMECC1, RAMECC2, RAMECC3};
/* CCL-2 YAP-03: initializer counts must match the counts the driver indexes with. */
_Static_assert((sizeof(ramecc_unit) / sizeof(ramecc_unit[0])) == RAMECC_UNIT_COUNT,
               "ramecc_unit initializer count");

static RAMECC_MonitorTypeDef *const ramecc_mon[] = {
    RAMECC1_Monitor1, RAMECC1_Monitor2, RAMECC1_Monitor3, RAMECC1_Monitor4,
    RAMECC1_Monitor5, RAMECC2_Monitor1, RAMECC2_Monitor2, RAMECC2_Monitor3,
    RAMECC2_Monitor4, RAMECC2_Monitor5, RAMECC3_Monitor1, RAMECC3_Monitor2,
};

/* Unit (domain) of monitor n: RAMECC_Unit value. */
static const uint32_t ramecc_domain[] = {
    (uint32_t)RAMECC_UNIT_D1, (uint32_t)RAMECC_UNIT_D1, (uint32_t)RAMECC_UNIT_D1,
    (uint32_t)RAMECC_UNIT_D1, (uint32_t)RAMECC_UNIT_D1, (uint32_t)RAMECC_UNIT_D2,
    (uint32_t)RAMECC_UNIT_D2, (uint32_t)RAMECC_UNIT_D2, (uint32_t)RAMECC_UNIT_D2,
    (uint32_t)RAMECC_UNIT_D2, (uint32_t)RAMECC_UNIT_D3, (uint32_t)RAMECC_UNIT_D3,
};
_Static_assert((sizeof(ramecc_mon) / sizeof(ramecc_mon[0])) == RAMECC_MONITOR_COUNT,
               "ramecc_mon initializer count");
_Static_assert((sizeof(ramecc_domain) / sizeof(ramecc_domain[0])) == RAMECC_MONITOR_COUNT,
               "ramecc_domain initializer count");

/* Monitors with 64 bit words (RM0433 3.2: AXI SRAM and ITCM-RAM): MxFDRH is valid. The others are
 * 32 bit words, MxFDRH is reserved and never read (the ETM RAM width is not given: HW-082). */
#define RAMECC_WIDE_MASK                                                                           \
    ((1UL << (uint32_t)RAMECC_MON_AXISRAM) | (1UL << (uint32_t)RAMECC_MON_ITCM))

#endif /* STM32H7_RAMECC_MAP_H */
