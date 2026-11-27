/* Debug MCU unit driver (Docs/v0.2_DBGMCU_CONTRACT.md). No static state, no waits. */
/* Library unit: spl_check.h link guard reference is produced here too (CHECK_LEVEL.md 3.2). */
#define SPL_LIBRARY_BUILD 1
#include "stm32h7_dbgmcu.h"

#define DBGMCU_DEV_ID_MASK 0x0FFFU
#define DBGMCU_FREEZE_REG(id) (((uint32_t)(id)) >> 5U)
#define DBGMCU_FREEZE_BIT(id) (((uint32_t)(id)) & 0x1FU)

/* Supported bits per freeze register, from the CMSIS bit definitions (contract DBG-7 table). */
static const uint32_t dbgmcu_freeze_valid[] = {
    DBGMCU_APB3FZ1_DBG_WWDG1,
    DBGMCU_APB1LFZ1_DBG_TIM2 | DBGMCU_APB1LFZ1_DBG_TIM3 | DBGMCU_APB1LFZ1_DBG_TIM4 |
        DBGMCU_APB1LFZ1_DBG_TIM5 | DBGMCU_APB1LFZ1_DBG_TIM6 | DBGMCU_APB1LFZ1_DBG_TIM7 |
        DBGMCU_APB1LFZ1_DBG_TIM12 | DBGMCU_APB1LFZ1_DBG_TIM13 | DBGMCU_APB1LFZ1_DBG_TIM14 |
        DBGMCU_APB1LFZ1_DBG_LPTIM1 | DBGMCU_APB1LFZ1_DBG_I2C1 | DBGMCU_APB1LFZ1_DBG_I2C2 |
        DBGMCU_APB1LFZ1_DBG_I2C3,
    DBGMCU_APB2FZ1_DBG_TIM1 | DBGMCU_APB2FZ1_DBG_TIM8 | DBGMCU_APB2FZ1_DBG_TIM15 |
        DBGMCU_APB2FZ1_DBG_TIM16 | DBGMCU_APB2FZ1_DBG_TIM17 | DBGMCU_APB2FZ1_DBG_HRTIM,
    DBGMCU_APB4FZ1_DBG_I2C4 | DBGMCU_APB4FZ1_DBG_LPTIM2 | DBGMCU_APB4FZ1_DBG_LPTIM3 |
        DBGMCU_APB4FZ1_DBG_LPTIM4 | DBGMCU_APB4FZ1_DBG_LPTIM5 | DBGMCU_APB4FZ1_DBG_RTC |
        DBGMCU_APB4FZ1_DBG_IWDG1};
/* CCL-2 YAP-03: the table covers the freeze registers 0..3 the code indexes with. */
_Static_assert((sizeof(dbgmcu_freeze_valid) / sizeof(dbgmcu_freeze_valid[0])) == 4U,
               "dbgmcu_freeze_valid initializer count");

static volatile uint32_t *DBGMCU_FreezeReg(uint32_t reg)
{
    volatile uint32_t *r;

    switch (reg)
    {
    case 0U:
        r = &DBGMCU->APB3FZ1;
        break;
    case 1U:
        r = &DBGMCU->APB1LFZ1;
        break;
    case 2U:
        r = &DBGMCU->APB2FZ1;
        break;
    default: /* 3U: callers have validated reg <= 3 */
        r = &DBGMCU->APB4FZ1;
        break;
    }
    return r;
}

/* Validates a freeze identifier without touching hardware. */
static SPL_Status DBGMCU_CheckFreezeId(DBGMCU_FreezeTypeDef id)
{
    uint32_t reg = DBGMCU_FREEZE_REG(id);
    uint32_t bit = DBGMCU_FREEZE_BIT(id);

    if (id == DBGMCU_FREEZE_FDCAN)
    {
        return SPL_ERR_UNSUPPORTED; /* APB1HFZ1 removed from RM0433 (HW-004): never accessed */
    }
    SPL_REQUIRE(reg <= 3U, SPL_ERR_PARAM);
    SPL_REQUIRE((dbgmcu_freeze_valid[reg] & ((uint32_t)1U << bit)) != 0U, SPL_ERR_PARAM);
    return SPL_OK;
}

static uint8_t DBGMCU_IsSupportedRev(uint32_t rev)
{
    return ((rev == 0x2001U) || (rev == 0x2003U) || (rev == DBGMCU_REV_T)) ? 1U : 0U;
}

SPL_Status DBGMCU_GetIdCode(uint16_t *dev_id, uint16_t *rev_id)
{
    uint32_t idc;

    SPL_REQUIRE(dev_id != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(rev_id != NULL, SPL_ERR_PARAM);
    idc = DBGMCU->IDCODE; /* single read */
    *dev_id = (uint16_t)(idc & DBGMCU_DEV_ID_MASK);
    *rev_id = (uint16_t)(idc >> DBGMCU_IDCODE_REV_ID_Pos);
    return SPL_OK;
}

SPL_Status DBGMCU_CheckRevision(void)
{
    uint32_t idc = DBGMCU->IDCODE; /* single read */
    uint32_t dev = idc & DBGMCU_DEV_ID_MASK;
    uint32_t rev = idc >> DBGMCU_IDCODE_REV_ID_Pos;

    if (idc == 0U)
    {
        return SPL_OK; /* DAPCLK off: IDC not readable, declaration is used (HW-011) */
    }
    if (dev != DBGMCU_DEV_ID_H743)
    {
        return SPL_ERR_UNSUPPORTED;
    }
    if (DBGMCU_IsSupportedRev(rev) == 0U)
    {
        return SPL_ERR_UNSUPPORTED;
    }
    if (rev != (uint32_t)SPL_H7_SILICON_REV)
    {
        return SPL_ERR_HW; /* declaration does not match the silicon: fix and rebuild */
    }
    return SPL_OK;
}

SPL_Status DBGMCU_GetRevision(uint16_t *rev_id)
{
    SPL_Status st;

    SPL_REQUIRE(rev_id != NULL, SPL_ERR_PARAM);
    st = DBGMCU_CheckRevision();
    if (st == SPL_OK)
    {
        *rev_id = (uint16_t)SPL_H7_SILICON_REV;
    }
    return st;
}

SPL_Status DBGMCU_SetLowPowerDebug(uint32_t modes)
{
    SPL_REQUIRE((modes & ~DBGMCU_LP_ALL) == 0U, SPL_ERR_PARAM);
    DBGMCU->CR = (DBGMCU->CR & ~DBGMCU_LP_ALL) | modes;
    if ((DBGMCU->CR & DBGMCU_LP_ALL) != modes)
    {
        return SPL_ERR_HW; /* write did not stick (DAPCLK off?) */
    }
    return SPL_OK;
}

SPL_Status DBGMCU_GetLowPowerDebug(uint32_t *modes)
{
    SPL_REQUIRE(modes != NULL, SPL_ERR_PARAM);
    *modes = DBGMCU->CR & DBGMCU_LP_ALL;
    return SPL_OK;
}

SPL_Status DBGMCU_SetDebugClocks(uint32_t clocks)
{
    SPL_REQUIRE((clocks & ~(DBGMCU_CLK_ALL | DBGMCU_CLK_TRACE)) == 0U, SPL_ERR_PARAM);
    if ((clocks & DBGMCU_CLK_TRACE) != 0U)
    {
        return SPL_ERR_UNSUPPORTED; /* v0.2: pll1_r_ck is never enabled (OPEN-DBG-6) */
    }
    DBGMCU->CR = (DBGMCU->CR & ~DBGMCU_CLK_ALL) | clocks;
    if ((DBGMCU->CR & DBGMCU_CLK_ALL) != clocks)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status DBGMCU_GetDebugClocks(uint32_t *clocks)
{
    SPL_REQUIRE(clocks != NULL, SPL_ERR_PARAM);
    *clocks = DBGMCU->CR & (DBGMCU_CLK_ALL | DBGMCU_CLK_TRACE);
    return SPL_OK;
}

SPL_Status DBGMCU_SetFreeze(DBGMCU_FreezeTypeDef id, uint8_t freeze)
{
    SPL_Status st = DBGMCU_CheckFreezeId(id);
    volatile uint32_t *reg;
    uint32_t mask;

    if (st != SPL_OK)
    {
        return st;
    }
    SPL_REQUIRE(freeze <= 1U, SPL_ERR_PARAM);
    reg = DBGMCU_FreezeReg(DBGMCU_FREEZE_REG(id));
    mask = (uint32_t)1U << DBGMCU_FREEZE_BIT(id);
    *reg = (*reg & ~mask) | ((freeze != 0U) ? mask : 0U);
    if ((((*reg & mask) != 0U) ? 1U : 0U) != freeze)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status DBGMCU_GetFreeze(DBGMCU_FreezeTypeDef id, uint8_t *frozen)
{
    SPL_Status st = DBGMCU_CheckFreezeId(id);

    if (st != SPL_OK)
    {
        return st;
    }
    SPL_REQUIRE(frozen != NULL, SPL_ERR_PARAM);
    *frozen =
        ((*DBGMCU_FreezeReg(DBGMCU_FREEZE_REG(id)) & ((uint32_t)1U << DBGMCU_FREEZE_BIT(id))) != 0U)
            ? 1U
            : 0U;
    return SPL_OK;
}
