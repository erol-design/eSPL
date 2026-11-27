/* SYSCFG driver (Docs/v0.2_SYSCFG_CONTRACT.md). No static state, no waits. */
/* Library unit: spl_check.h link guard reference is produced here too (CHECK_LEVEL.md 3.2). */
#define SPL_LIBRARY_BUILD 1
#include "stm32h7_syscfg.h"
#include "stm32h7_dbgmcu.h"
#include "stm32h7_pkg_pins.h"

#define SYSCFG_EXTI_LINES 16U
#define SYSCFG_EXTI_CODE_MAX 0xAU /* 1010: PK (RM0433 12.3.2-12.3.5) */
#define SYSCFG_PORT_K 10U
#define SYSCFG_PK_LAST_LINE 7U /* PK[15:8] are not used (RM0433 12.3.4, 12.3.5) */
#define SYSCFG_UR_LAST 17U
#define SYSCFG_CODE_MAX 15U

static uint8_t SYSCFG_ClockOn(void)
{
    return ((RCC->APB4ENR & RCC_APB4ENR_SYSCFGEN) != 0U) ? 1U : 0U;
}

static uint8_t SYSCFG_CsiOn(void)
{
    return ((RCC->CR & RCC_CR_CSION) != 0U) ? 1U : 0U;
}

SPL_Status SYSCFG_GetPackage(uint32_t *pkg)
{
    SPL_REQUIRE(pkg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(SYSCFG_ClockOn() != 0U, SPL_ERR_STATE);
    *pkg = SYSCFG->PKGR & SYSCFG_PKGR_PKG;
    return SPL_OK;
}

SPL_Status SYSCFG_SetAnalogSwitch(uint32_t switches, uint8_t open)
{
    SPL_REQUIRE(switches != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((switches & ~SYSCFG_ASW_ALL) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(open <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(SYSCFG_ClockOn() != 0U, SPL_ERR_STATE);
    SYSCFG->PMCR = (SYSCFG->PMCR & ~switches) | ((open != 0U) ? switches : 0U);
    return SPL_OK;
}

SPL_Status SYSCFG_GetAnalogSwitch(uint32_t *open_switches)
{
    SPL_REQUIRE(open_switches != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(SYSCFG_ClockOn() != 0U, SPL_ERR_STATE);
    *open_switches = SYSCFG->PMCR & SYSCFG_ASW_ALL;
    return SPL_OK;
}

SPL_Status SYSCFG_SetAnalogSwitchSupply(uint32_t supply)
{
    uint32_t value;
    SPL_Status st;

    if (supply == SYSCFG_ASW_SUPPLY_VDDA)
    {
        value = 0U;
    }
    else if (supply == SYSCFG_ASW_SUPPLY_VDDA_BOOST)
    {
        value = SYSCFG_PMCR_BOOSTEN;
    }
    else if (supply == SYSCFG_ASW_SUPPLY_VDD)
    {
        value = SYSCFG_PMCR_BOOSTVDDSEL; /* BOOSTE must stay cleared with VDD (RM0433 12.3.1) */
    }
    else
    {
        return SPL_ERR_PARAM;
    }
    SPL_REQUIRE(SYSCFG_ClockOn() != 0U, SPL_ERR_STATE);
    if (supply == SYSCFG_ASW_SUPPLY_VDD)
    {
        st = DBGMCU_CheckRevision(); /* BOOSTVDDSEL: revision X and higher */
        if (st != SPL_OK)
        {
            return st;
        }
    }
    SYSCFG->PMCR =
        (SYSCFG->PMCR & ~(SYSCFG_PMCR_BOOSTEN | SYSCFG_PMCR_BOOSTVDDSEL)) | value; /* one store */
    return SPL_OK;
}

SPL_Status SYSCFG_SetFastModePlus(uint32_t mask, uint8_t enable)
{
    SPL_REQUIRE(mask != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((mask & ~SYSCFG_FMP_ALL) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(enable <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(SYSCFG_ClockOn() != 0U, SPL_ERR_STATE);
    SYSCFG->PMCR = (SYSCFG->PMCR & ~mask) | ((enable != 0U) ? mask : 0U);
    return SPL_OK;
}

SPL_Status SYSCFG_SetExtiSource(uint32_t line, GPIO_TypeDef *port)
{
    uint32_t idx = PKG_PortIndex(port);
    uint32_t sh;
    uint32_t bit;
    SPL_Status st;

    SPL_REQUIRE(line < SYSCFG_EXTI_LINES, SPL_ERR_PARAM);
    SPL_REQUIRE(idx != PKG_PORT_INVALID, SPL_ERR_PARAM);
    SPL_REQUIRE(!((idx == SYSCFG_PORT_K) && (line > SYSCFG_PK_LAST_LINE)),
                SPL_ERR_PARAM); /* PK[15:8] not used */
    SPL_REQUIRE(SYSCFG_ClockOn() != 0U, SPL_ERR_STATE);
    bit = (uint32_t)1U << line;
    st = PKG_CheckPins(idx, bit, 1U);
    if (st != SPL_OK)
    {
        return st; /* UNSUPPORTED (package), PARAM (pin not in package), STATE (switch open) */
    }
    SPL_REQUIRE(((EXTI->IMR1 | EXTI->EMR1 | EXTI->D3PMR1) & bit) == 0U,
                SPL_ERR_STATE); /* line unmasked: changing the source could create a false edge */
    sh = (line & 3U) * 4U;
    SYSCFG->EXTICR[line >> 2U] =
        (SYSCFG->EXTICR[line >> 2U] & ~((uint32_t)0xFU << sh)) | (idx << sh);
    return SPL_OK;
}

SPL_Status SYSCFG_GetExtiSource(uint32_t line, uint32_t *port_index)
{
    uint32_t code;

    SPL_REQUIRE(line < SYSCFG_EXTI_LINES, SPL_ERR_PARAM);
    SPL_REQUIRE(port_index != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(SYSCFG_ClockOn() != 0U, SPL_ERR_STATE);
    code = (SYSCFG->EXTICR[line >> 2U] >> ((line & 3U) * 4U)) & 0xFU;
    *port_index = code;
    if (code > SYSCFG_EXTI_CODE_MAX)
    {
        return SPL_ERR_HW; /* reserved code in the register: keep it visible */
    }
    return SPL_OK;
}

SPL_Status SYSCFG_EnableCompensationCell(uint32_t code_source)
{
    SPL_REQUIRE(code_source <= SYSCFG_COMP_CODE_REGISTER, SPL_ERR_PARAM);
    SPL_REQUIRE(SYSCFG_ClockOn() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(SYSCFG_CsiOn() != 0U,
                SPL_ERR_STATE); /* READY never sets without CSI (RM0433 12.3.7) */
    SYSCFG->CCCSR = (SYSCFG->CCCSR & ~(SYSCFG_CCCSR_CS | SYSCFG_CCCSR_EN)) |
                    ((code_source != 0U) ? SYSCFG_CCCSR_CS : 0U) | SYSCFG_CCCSR_EN;
    return SPL_OK;
}

SPL_Status SYSCFG_DisableCompensationCell(void)
{
    SPL_REQUIRE(SYSCFG_ClockOn() != 0U, SPL_ERR_STATE);
    SYSCFG->CCCSR = SYSCFG->CCCSR & ~SYSCFG_CCCSR_EN;
    return SPL_OK;
}

SPL_Status SYSCFG_GetCompensationStatus(void)
{
    uint32_t cccsr;

    SPL_REQUIRE(SYSCFG_ClockOn() != 0U, SPL_ERR_STATE);
    cccsr = SYSCFG->CCCSR;
    SPL_REQUIRE((cccsr & SYSCFG_CCCSR_EN) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(SYSCFG_CsiOn() != 0U, SPL_ERR_STATE);
    if ((cccsr & SYSCFG_CCCSR_READY) == 0U)
    {
        return SPL_BUSY;
    }
    return SPL_OK;
}

SPL_Status SYSCFG_GetCompensationValue(uint8_t *pmos, uint8_t *nmos)
{
    SPL_Status st;
    uint32_t ccvr;

    SPL_REQUIRE(pmos != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(nmos != NULL, SPL_ERR_PARAM);
    st = SYSCFG_GetCompensationStatus(); /* same order: clock, EN, CSI, READY */
    if (st != SPL_OK)
    {
        return st;
    }
    ccvr = SYSCFG->CCVR;
    *pmos = (uint8_t)((ccvr & SYSCFG_CCVR_PCV) >> SYSCFG_CCVR_PCV_Pos);
    *nmos = (uint8_t)((ccvr & SYSCFG_CCVR_NCV) >> SYSCFG_CCVR_NCV_Pos);
    return SPL_OK;
}

SPL_Status SYSCFG_SetCompensationCode(uint8_t pmos, uint8_t nmos)
{
    SPL_REQUIRE(pmos <= SYSCFG_CODE_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE(nmos <= SYSCFG_CODE_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE(SYSCFG_ClockOn() != 0U, SPL_ERR_STATE);
    SYSCFG->CCCR =
        ((uint32_t)pmos << SYSCFG_CCCR_PCC_Pos) | ((uint32_t)nmos << SYSCFG_CCCR_NCC_Pos);
    return SPL_OK;
}

SPL_Status SYSCFG_SetIoHighSpeedLowVoltage(uint8_t enable, uint32_t vdd_mv)
{
    SPL_REQUIRE(enable <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(!((enable != 0U) &&
                  ((vdd_mv < SYSCFG_HSLV_VDD_MIN_MV) || (vdd_mv > SYSCFG_HSLV_VDD_MAX_MV))),
                SPL_ERR_PARAM); /* declared VDD above 2.7 V: HSLV might be destructive */
    SPL_REQUIRE(SYSCFG_ClockOn() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(!((enable != 0U) && ((SYSCFG->UR17 & SYSCFG_UR17_IOHSLV) == 0U)),
                SPL_ERR_STATE); /* IO_HSLV option bit not programmed: HSLV would have no effect */
    SYSCFG->CCCSR =
        (SYSCFG->CCCSR & ~SYSCFG_CCCSR_HSLV) | ((enable != 0U) ? SYSCFG_CCCSR_HSLV : 0U);
    return SPL_OK;
}

SPL_Status SYSCFG_LockBreakSources(uint32_t sources)
{
    SPL_Status st;

    SPL_REQUIRE(sources != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((sources & ~SYSCFG_BRK_ALL) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(SYSCFG_ClockOn() != 0U, SPL_ERR_STATE);
    st = DBGMCU_CheckRevision(); /* ERRATA ES0392 2.2.2: no system break on rev Y/W */
    if (st != SPL_OK)
    {
        return st;
    }
    SYSCFG->CFGR = sources; /* rs bits: 0 has no effect, earlier locks stay; no RMW */
    if ((SYSCFG->CFGR & sources) != sources)
    {
        return SPL_ERR_HW; /* lock not taken */
    }
    return SPL_OK;
}

SPL_Status SYSCFG_GetBreakSources(uint32_t *sources)
{
    SPL_REQUIRE(sources != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(SYSCFG_ClockOn() != 0U, SPL_ERR_STATE);
    *sources = SYSCFG->CFGR & SYSCFG_BRK_ALL;
    return SPL_OK;
}

SPL_Status SYSCFG_ReadUserRegister(uint32_t index, uint32_t *value)
{
    SPL_REQUIRE(index <= SYSCFG_UR_LAST, SPL_ERR_PARAM);
    SPL_REQUIRE(value != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(index != 1U,
                SPL_ERR_UNSUPPORTED); /* UR1 not in RM0433 Rev 9 (HW-004): never accessed */
    SPL_REQUIRE(SYSCFG_ClockOn() != 0U, SPL_ERR_STATE);
    *value = (&SYSCFG->UR0)[index]; /* UR0..UR17 are consecutive words from offset 0x300 */
    return SPL_OK;
}
