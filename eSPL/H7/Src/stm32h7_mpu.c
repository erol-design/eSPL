/* Armv7-M MPU helpers (Docs/v0.2_CACHE_MPU_CONTRACT.md). No static state, no waits. */
/* Library unit: spl_check.h link guard reference is produced here too (CHECK_LEVEL.md 3.2). */
#define SPL_LIBRARY_BUILD 1
#include "stm32h7_mpu.h"

#define MPU_PERIPH_FIRST 0x40000000U /* RM0433 Table 7: Peripherals, Device */
#define MPU_PERIPH_LAST 0x5FFFFFFFU
#define MPU_SRD_ALL 0xFFU

/* Attributes per MPU_MemTypeDef (contract MPU type table; no write-through entry, ES0392 2.1.1). */
static const uint32_t mpu_attr[4] = {
    (uint32_t)ARM_MPU_ACCESS_ORDERED, (uint32_t)ARM_MPU_ACCESS_DEVICE(1U),
    (uint32_t)ARM_MPU_ACCESS_(1U, 0U, 0U, 0U), (uint32_t)ARM_MPU_ACCESS_(1U, 0U, 1U, 1U)};

static uint32_t MPU_RegionCount(void)
{
    return (uint32_t)((MPU->TYPE & MPU_TYPE_DREGION_Msk) >> MPU_TYPE_DREGION_Pos);
}

static uint32_t MPU_IsOn(void)
{
    return ((MPU->CTRL & MPU_CTRL_ENABLE_Msk) != 0U) ? 1U : 0U;
}

static uint32_t MPU_DCacheOn(void)
{
    return ((SCB->CCR & SCB_CCR_DC_Msk) != 0U) ? 1U : 0U;
}

static uint32_t MPU_IsAccessValid(uint32_t ap)
{
    return ((ap <= ARM_MPU_AP_FULL) || (ap == ARM_MPU_AP_PRO) || (ap == ARM_MPU_AP_RO)) ? 1U : 0U;
}

/* Region parameters (contract MPU-2 PARAM list). No hardware access. */
static SPL_Status MPU_CheckRegion(const MPU_RegionTypeDef *cfg, uint32_t n)
{
    uint32_t type = (uint32_t)cfg->type;
    uint32_t ap = (uint32_t)cfg->access;
    uint32_t len_m1;
    uint32_t last;

    SPL_REQUIRE(cfg->number != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->number < n,
                SPL_ERR_PARAM); /* ERRATA ES0392 2.1.2: region 0 is the library background region */
    SPL_REQUIRE(cfg->size >= ARM_MPU_REGION_SIZE_32B, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->size <= ARM_MPU_REGION_SIZE_4GB, SPL_ERR_PARAM);
    /* Region length - 1 without overflow: size <= 31, 2U << 31U == 0 -> 0xFFFFFFFF for 4 GB. */
    len_m1 = ((uint32_t)2U << cfg->size) - 1U;
    SPL_REQUIRE((cfg->base & len_m1) == 0U, SPL_ERR_PARAM);
    last = cfg->base + len_m1; /* base aligned: no wrap */
    SPL_REQUIRE(cfg->srd <= MPU_SRD_ALL, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->srd != MPU_SRD_ALL, SPL_ERR_PARAM);
    SPL_REQUIRE(!((cfg->srd != 0U) && (cfg->size < ARM_MPU_REGION_SIZE_256B)), SPL_ERR_PARAM);
    if (type > (uint32_t)MPU_MEM_NORMAL_WBWA) /* ERRATA ES0392 2.1.1: no write-through type */
    {
        return SPL_ERR_PARAM;
    }
    SPL_REQUIRE(MPU_IsAccessValid(ap) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->execute <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(!((type <= (uint32_t)MPU_MEM_DEVICE) && (cfg->execute != 0U)),
                SPL_ERR_PARAM); /* RM0433 Table 7: Device areas are execute never */
    SPL_REQUIRE(!((type >= (uint32_t)MPU_MEM_NORMAL_NONCACHEABLE) &&
                  (cfg->base <= MPU_PERIPH_LAST) && (last >= MPU_PERIPH_FIRST)),
                SPL_ERR_PARAM); /* METHOD 1.7: peripherals are never made Normal */
    if ((type == (uint32_t)MPU_MEM_NORMAL_WBWA) &&
        ((ap == ARM_MPU_AP_NONE) || (ap == ARM_MPU_AP_PRIV) || (ap == ARM_MPU_AP_PRO)))
    {
        /* ERRATA ES0392 2.1.2: a PLD may line-fill a cacheable region it may not read */
        return SPL_ERR_PARAM;
    }
    return SPL_OK;
}

SPL_Status MPU_GetRegionCount(uint32_t *count)
{
    uint32_t n;

    SPL_REQUIRE(count != NULL, SPL_ERR_PARAM);
    n = MPU_RegionCount();
    if (n == 0U)
    {
        return SPL_ERR_UNSUPPORTED;
    }
    *count = n;
    return SPL_OK;
}

SPL_Status MPU_ConfigRegion(const MPU_RegionTypeDef *cfg)
{
    uint32_t n;
    SPL_Status st;

    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    n = MPU_RegionCount();
    if (n == 0U)
    {
        return SPL_ERR_UNSUPPORTED;
    }
    st = MPU_CheckRegion(cfg, n);
    if (st != SPL_OK)
    {
        return st;
    }
    SPL_REQUIRE(MPU_IsOn() == 0U, SPL_ERR_STATE); /* change regions only with the MPU disabled */
    MPU->RNR = cfg->number;
    MPU->RBAR = cfg->base; /* VALID = 0: region taken from RNR */
    MPU->RASR = (uint32_t)ARM_MPU_RASR_EX((cfg->execute != 0U) ? 0U : 1U, (uint32_t)cfg->access,
                                          mpu_attr[(uint32_t)cfg->type], cfg->srd, cfg->size);
    return SPL_OK;
}

SPL_Status MPU_DisableRegion(uint32_t number)
{
    uint32_t n = MPU_RegionCount();

    if (n == 0U)
    {
        return SPL_ERR_UNSUPPORTED;
    }
    SPL_REQUIRE(number != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(number < n,
                SPL_ERR_PARAM); /* ERRATA ES0392 2.1.2: region 0 belongs to the library */
    SPL_REQUIRE(MPU_IsOn() == 0U, SPL_ERR_STATE);
    MPU->RNR = number;
    MPU->RASR = 0U;
    return SPL_OK;
}

SPL_Status MPU_Enable(void)
{
    if (MPU_RegionCount() == 0U)
    {
        return SPL_ERR_UNSUPPORTED;
    }
    SPL_REQUIRE(MPU_IsOn() == 0U, SPL_ERR_STATE);
    SPL_REQUIRE(MPU_DCacheOn() == 0U, SPL_ERR_STATE);
    /* ERRATA ES0392 2.1.2: region 0 = whole 4 GB, XN, no access, Strongly-ordered */
    MPU->RNR = 0U;
    MPU->RBAR = 0U;
    MPU->RASR = MPU_RASR0_BACKGROUND;
    __DMB();
    MPU->CTRL = (uint32_t)MPU_CTRL_ENABLE_Msk; /* PRIVDEFENA = 0, HFNMIENA = 0 */
    __DSB();
    __ISB();
    return SPL_OK;
}

SPL_Status MPU_Disable(void)
{
    if (MPU_IsOn() == 0U)
    {
        return SPL_OK;
    }
    SPL_REQUIRE(MPU_DCacheOn() == 0U,
                SPL_ERR_STATE); /* uncached DMA buffers would become cacheable silently */
    __DMB();
    MPU->CTRL = 0U;
    __DSB();
    __ISB();
    return SPL_OK;
}

SPL_Status MPU_IsEnabled(uint32_t *enabled)
{
    SPL_REQUIRE(enabled != NULL, SPL_ERR_PARAM);
    if (MPU_RegionCount() == 0U)
    {
        return SPL_ERR_UNSUPPORTED;
    }
    *enabled = MPU_IsOn();
    return SPL_OK;
}
